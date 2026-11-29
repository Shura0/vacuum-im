#include "messagereactions.h"
#include "reactionpickerdialog.h"

#include <QCursor>
#include <QDateTime>
#include <QDomElement>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <algorithm>

#include <definitions/actiongroups.h>
#include <definitions/messageeditororders.h>
#include <definitions/messagemarks.h>
#include <definitions/messageviewurlhandlerorders.h>
#include <definitions/messagestylehandlerorders.h>
#include <definitions/namespaces.h>
#include <definitions/optionnodes.h>
#include <definitions/optionvalues.h>
#include <definitions/optionwidgetorders.h>
#include <interfaces/imultiuserchat.h>
#include <interfaces/istanzaprocessor.h>
#include <utils/stanza.h>
#include <utils/action.h>
#include <utils/logger.h>
#include <utils/menu.h>

#define REACTIONS_MAXEMOJISPERSTANZA      16
#define REACTIONS_MAXEMOJILENGTH          32
#define REACTIONS_MAXEMOJISINLINE         12
#define REACTIONS_MAXMESSAGES             2000
#define REACTIONS_MAXALIASESPERCHAT       1000
#define REACTIONS_SAVEDELAY               2000
#define REACTIONS_RECENTCOUNT             8
#define REACTIONS_PENDINGSENDTIME         120000
#define REACTIONS_SCHEME                  "vacuum-reaction"

// Invisible anchors bounding the reactions line of one message. The other
// marks plugins use U+200B..U+200D and U+2060..U+206F for their own tokens, so
// the reaction tokens carry a fixed two character prefix and are two
// characters longer than the counter tokens of the message correction plugin.
static QString reactionAnchorToken(quint64 ASeed)
{
	static const ushort keys[] = {0x2060,0x2061,0x2062,0x2063,0x2064,0x2065,0x2066,0x2067,
		0x2068,0x2069,0x206A,0x206B,0x206C,0x206D,0x206E,0x206F};
	QString token;
	token += QChar(0x206F);
	token += QChar(0x206D);
	for (int i=0; i<6; i++)
	{
		token += QChar(keys[ASeed % 16]);
		ASeed /= 16;
	}
	return token;
}

// The reactions are a nested table inside the message cell. The anchor token
// stays in the text block of the message, the table is the frame that starts
// right after it (a trailing token would add an empty line below the chips).
static QTextFrame *reactionFrameAt(QTextDocument *ADocument, int APosition)
{
	QTextFrame *frame = ADocument->frameAt(APosition);
	if (frame == NULL)
		return NULL;
	if (frame!=ADocument->rootFrame()
		&& (frame->firstPosition()==APosition || frame->firstPosition()==APosition+1))
		return frame;
	foreach (QTextFrame *child, frame->childFrames())
		if (child->firstPosition()==APosition || child->firstPosition()==APosition+1)
			return child;
	return NULL;
}

MessageReactions::MessageReactions()
{
	FPluginManager = NULL;
	FMessageProcessor = NULL;
	FStanzaProcessor = NULL;
	FMessageWidgets = NULL;
	FMultiUserChats = NULL;
	FDiscovery = NULL;
	FOptionsManager = NULL;

	FStateLoaded = false;
	FTokenSeed = 0;

	FSaveTimer.setSingleShot(true);
	connect(&FSaveTimer,&QTimer::timeout,this,[this]() { saveState(); });
}

MessageReactions::~MessageReactions()
{
	if (FSaveTimer.isActive() && FStateLoaded)
		saveState();
	if (FMessageProcessor)
		FMessageProcessor->removeMessageEditor(MEO_MESSAGEREACTIONS,this);
	if (FMessageWidgets)
	{
		FMessageWidgets->removeStyleHandler(MSHO_MESSAGEREACTIONS,this);
		FMessageWidgets->removeViewUrlHandler(MVUHO_MESSAGEREACTIONS,this);
	}
	if (FOptionsManager)
		FOptionsManager->removeOptionsDialogHolder(this);
}

void MessageReactions::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("Message Reactions");
	APluginInfo->description = tr("Shows the reactions of the contacts to the messages and allows to add own reactions (XEP-0444)");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Vacuum-IM";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(MESSAGEPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(STANZAPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(MESSAGEWIDGETS_UUID));
	APluginInfo->dependences.append(QUuid(MULTIUSERCHAT_UUID));
	APluginInfo->dependences.append(QUuid(SERVICEDISCOVERY_UUID));
	APluginInfo->dependences.append(QUuid(OPTIONSMANAGER_UUID));
}

bool MessageReactions::initConnections(IPluginManager *APluginManager, int &AInitOrder)
{
	Q_UNUSED(AInitOrder);

	FPluginManager = APluginManager;

	IPlugin *plugin = APluginManager->pluginInterface("IMessageProcessor").value(0,NULL);
	if (plugin)
	{
		FMessageProcessor = qobject_cast<IMessageProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IStanzaProcessor").value(0,NULL);
	if (plugin)
	{
		FStanzaProcessor = qobject_cast<IStanzaProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IMessageWidgets").value(0,NULL);
	if (plugin)
	{
		FMessageWidgets = qobject_cast<IMessageWidgets *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IMultiUserChatManager").value(0,NULL);
	if (plugin)
	{
		FMultiUserChats = qobject_cast<IMultiUserChatManager *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IServiceDiscovery").value(0,NULL);
	if (plugin)
	{
		FDiscovery = qobject_cast<IServiceDiscovery *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IOptionsManager").value(0,NULL);
	if (plugin)
	{
		FOptionsManager = qobject_cast<IOptionsManager *>(plugin->instance());
	}

	return FMessageProcessor!=NULL && FStanzaProcessor!=NULL && FMessageWidgets!=NULL;
}

bool MessageReactions::initObjects()
{
	// The option has to exist before the discovery feature is assembled from
	// its value: the settings page is registered later, in initSettings().
	Options::setDefaultValue(OPV_MESSAGES_REACTIONSENABLED,true);

	updateDiscoFeature();

	if (FMessageProcessor)
	{
		FMessageProcessor->insertMessageEditor(MEO_MESSAGEREACTIONS,this);
	}
	if (FMessageWidgets)
	{
		FMessageWidgets->insertStyleHandler(MSHO_MESSAGEREACTIONS,this);
		FMessageWidgets->insertViewUrlHandler(MVUHO_MESSAGEREACTIONS,this);
		connect(FMessageWidgets->instance(),SIGNAL(chatWindowCreated(IMessageChatWindow *)),SLOT(onChatWindowCreated(IMessageChatWindow *)));
		foreach (IMessageChatWindow *window, FMessageWidgets->chatWindows())
			watchWindow(window);
	}
	if (FMultiUserChats)
	{
		connect(FMultiUserChats->instance(),SIGNAL(multiChatWindowCreated(IMultiUserChatWindow *)),SLOT(onMultiChatWindowCreated(IMultiUserChatWindow *)));
		foreach (IMultiUserChatWindow *window, FMultiUserChats->multiChatWindows())
			watchWindow(window);
	}

	connect(Options::instance(),SIGNAL(optionsChanged(const OptionsNode &)),SLOT(onOptionsChanged(const OptionsNode &)));
	return true;
}

bool MessageReactions::initSettings()
{
	if (FOptionsManager)
	{
		FOptionsManager->insertOptionsDialogHolder(this);
	}

	return true;
}

QMultiMap<int, IOptionsDialogWidget *> MessageReactions::optionsDialogWidgets(const QString &ANodeId, QWidget *AParent)
{
	QMultiMap<int, IOptionsDialogWidget *> widgets;
	if (FOptionsManager && ANodeId==OPN_MESSAGES)
	{
		widgets.insert(OWO_MESSAGES_REACTIONSENABLED,
			FOptionsManager->newOptionsDialogWidget(Options::node(OPV_MESSAGES_REACTIONSENABLED),
				tr("Show message reactions (XEP-0444)"),AParent));
	}
	return widgets;
}

bool MessageReactions::messageReadWrite(int AOrder, const Jid &AStreamJid, Message &AMessage, int ADirection)
{
	Q_UNUSED(AOrder);

	// Reactions are only observed: the editor chain must continue so the
	// message is archived and displayed by its regular handler.
	if (!isEnabled() || !AStreamJid.isValid())
		return false;
	if (AMessage.type() == Message::Error)
	{
		revertPendingSend(AMessage);
		return false;
	}
	if (AMessage.type()!=Message::Chat && AMessage.type()!=Message::GroupChat)
		return false;

	rememberOriginId(AStreamJid,AMessage,ADirection);

	QString key;
	QString messageId;
	QString senderId;
	QStringList emojis;
	if (!parseReactionStanza(AStreamJid,AMessage,ADirection,key,messageId,senderId,emojis))
		return false;

	LOG_STRM_DEBUG(AStreamJid,QString("Message reactions received, from=%1, id=%2, sender=%3, count=%4")
		.arg(AMessage.fromJid().full()).arg(messageId).arg(senderId).arg(emojis.count()));

	applyReactions(key,messageId,senderId,emojis);

	const Jid contactJid = ADirection==IMessageProcessor::DirectionIn ? AMessage.fromJid() : AMessage.toJid();
	patchChat(AStreamJid,contactJid,messageId);

	return false;
}

bool MessageReactions::messageStyleContentInsert(int AOrder, QWidget *AWidget, const QString &AHtml, QString &AModifiedHtml, const IMessageStyleContentOptions &AOptions)
{
	Q_UNUSED(AOrder);
	Q_UNUSED(AWidget);
	Q_UNUSED(AHtml);
	Q_UNUSED(AModifiedHtml);
	Q_UNUSED(AOptions);
	return false;
}

QString MessageReactions::messageStyleContentSlot(int AOrder, QWidget *AWidget, const QString &ASlotName, bool ASlotInTemplate, const IMessageStyleContentOptions &AOptions)
{
	Q_UNUSED(ASlotInTemplate);

	if (AOrder != MSHO_MESSAGEREACTIONS || ASlotName != MSM_CONTENT_SLOT_MARKS)
		return QString();

	if (AWidget==NULL || !isEnabled()
		|| (AOptions.kind!=IMessageStyleContentOptions::KindMessage
			&& AOptions.kind!=IMessageStyleContentOptions::KindMeCommand)
		|| AOptions.messageId.isEmpty())
		return QString();

	QTextBrowser *browser = qobject_cast<QTextBrowser *>(AWidget);
	if (browser == NULL)
		return QString();

	IMessageWindow *window = windowForStyleWidget(AWidget);
	if (window == NULL)
		return QString();

	loadState();
	pruneAnchors();

	// The anchor pins the reactions of this message in the style document: a
	// later reaction replaces the table which follows it. When there are no
	// reactions the anchor stays alone in the text and nothing is drawn.
	ReactionAnchor anchor;
	anchor.browser = browser;
	anchor.messageId = AOptions.messageId;
	anchor.token = newAnchorToken();
	anchor.outgoing = (AOptions.direction == IMessageStyleContentOptions::DirectionOut);
	FAnchors.append(anchor);

	return anchor.token + reactionHtml(chatKeyForWindow(window),AOptions.messageId,ownSenderId(window),!anchor.outgoing);
}

bool MessageReactions::isEnabled() const
{
	return Options::node(OPV_MESSAGES_REACTIONSENABLED).value().toBool();
}

void MessageReactions::updateDiscoFeature()
{
	if (FDiscovery)
	{
		IDiscoFeature dfeature;
		dfeature.var = NS_MESSAGE_REACTIONS;
		dfeature.active = isEnabled();
		dfeature.name = tr("Message Reactions");
		dfeature.description = tr("Supports showing the reactions of the contacts to the messages");
		FDiscovery->insertDiscoFeature(dfeature);
	}
}

void MessageReactions::rememberOriginId(const Jid &AStreamJid, const Message &AMessage, int ADirection)
{
	// XEP-0444 lets the sender reference the <origin-id/> of the target
	// message. The document anchors are bound to the stanza id, so the alias
	// has to be resolved before the reaction is stored.
	QDomElement origin = AMessage.stanza().firstElement("origin-id",NS_STANZA_ID);
	if (origin.isNull())
		return;

	const QString alias = origin.attribute("id").trimmed();
	if (alias.isEmpty() || alias == AMessage.id())
		return;

	const Jid contactJid = ADirection==IMessageProcessor::DirectionIn ? AMessage.fromJid() : AMessage.toJid();
	const QString key = chatKey(AStreamJid,contactJid);
	if (FAliases.value(key).count() >= REACTIONS_MAXALIASESPERCHAT)
		FAliases.remove(key);
	FAliases[key].insert(alias,AMessage.id());
}

QString MessageReactions::resolveMessageId(const QString &AChatKey, const QString &AMessageId) const
{
	QHash<QString, QHash<QString, QString> >::const_iterator chat = FAliases.constFind(AChatKey);
	if (chat != FAliases.constEnd())
	{
		QHash<QString, QString>::const_iterator alias = chat->constFind(AMessageId);
		if (alias != chat->constEnd())
			return alias.value();
	}
	return AMessageId;
}

bool MessageReactions::parseReactionStanza(const Jid &AStreamJid, const Message &AMessage, int ADirection,
	QString &AChatKey, QString &AMessageId, QString &ASenderId, QStringList &AEmojis) const
{
	QDomElement reactions = AMessage.stanza().firstElement("reactions",NS_MESSAGE_REACTIONS);
	if (reactions.isNull())
		return false;

	const QString targetId = reactions.attribute("id").trimmed();
	if (targetId.isEmpty())
		return false;

	const QString streamJid = AStreamJid.pBare();
	const Jid peerJid = (ADirection==IMessageProcessor::DirectionIn ? AMessage.fromJid() : AMessage.toJid()).pBare();
	if (peerJid.isEmpty())
		return false;

	if (AMessage.type() == Message::GroupChat)
	{
		// Reactions of a room are bound to the occupant: in semi-anonymous
		// rooms the real JID is not known, so the nickname is the identity.
		if (ADirection == IMessageProcessor::DirectionIn)
		{
			if (!AMessage.fromJid().hasResource())
				return false;
			ASenderId = AMessage.fromJid().resource();
		}
		else
		{
			// The room echoes our own messages to us, a truly outgoing
			// reaction is only seen through the account itself.
			ASenderId = streamJid;
		}
	}
	else
	{
		// In a one-to-one chat only the two sides of the dialog may react.
		ASenderId = ADirection==IMessageProcessor::DirectionIn ? AMessage.fromJid().pBare() : streamJid;
		if (ASenderId!=peerJid.pBare() && ASenderId!=streamJid)
			return false;
	}

	AEmojis.clear();
	for (QDomElement elem = reactions.firstChildElement("reaction");
		!elem.isNull(); elem = elem.nextSiblingElement("reaction"))
	{
		const QString ns = !elem.namespaceURI().isEmpty() ? elem.namespaceURI() : reactions.namespaceURI();
		if (ns != NS_MESSAGE_REACTIONS)
			continue;

		const QString emoji = elem.text().trimmed();
		if (emoji.isEmpty() || emoji.length()>REACTIONS_MAXEMOJILENGTH || AEmojis.contains(emoji))
			continue;

		AEmojis.append(emoji);
		if (AEmojis.count() >= REACTIONS_MAXEMOJISPERSTANZA)
			break;
	}

	AChatKey = chatKey(AStreamJid,peerJid);
	AMessageId = resolveMessageId(AChatKey,targetId);
	return true;
}

void MessageReactions::applyReactions(const QString &AChatKey, const QString &AMessageId, const QString &ASenderId, const QStringList &AEmojis)
{
	loadState();

	MessageEntry &entry = FReactions[AChatKey][AMessageId];
	if (entry.time <= 0)
		entry.time = QDateTime::currentSecsSinceEpoch();

	if (AEmojis.isEmpty())
	{
		// An empty <reactions/> element removes everything this sender added.
		entry.senders.remove(ASenderId);
	}
	else
	{
		// The stanza always carries the complete set of the sender, so the
		// previous set is replaced rather than merged.
		entry.senders.insert(ASenderId,AEmojis);
		foreach (const QString &emoji, AEmojis)
			if (!entry.emojiOrder.contains(emoji))
				entry.emojiOrder.append(emoji);
	}

	if (entry.emojiOrder.count() > REACTIONS_MAXEMOJISPERSTANZA*4)
	{
		QStringList used;
		foreach (const QStringList &emojis, entry.senders)
			foreach (const QString &emoji, emojis)
				if (!used.contains(emoji))
					used.append(emoji);
		entry.emojiOrder = used;
	}

	if (entry.senders.isEmpty())
	{
		FReactions[AChatKey].remove(AMessageId);
		if (FReactions.value(AChatKey).isEmpty())
			FReactions.remove(AChatKey);
	}

	pruneState();
	scheduleStateSave();
}

QString MessageReactions::reactionHtml(const QString &AChatKey, const QString &AMessageId, const QString &AOwnSenderId, bool ACanReact) const
{
	QHash<QString, QHash<QString, MessageEntry> >::const_iterator chat = FReactions.constFind(AChatKey);
	if (chat == FReactions.constEnd())
		return QString();

	QHash<QString, MessageEntry>::const_iterator message = chat->constFind(AMessageId);
	if (message == chat->constEnd())
		return QString();

	QHash<QString, int> counts;
	foreach (const QStringList &emojis, message->senders)
		foreach (const QString &emoji, emojis)
			counts[emoji]++;

	const QStringList ownEmojis = message->senders.value(AOwnSenderId);

	QStringList cells;
	foreach (const QString &emoji, message->emojiOrder)
	{
		const int count = counts.value(emoji);
		if (count <= 0 || cells.count() >= REACTIONS_MAXEMOJISINLINE)
			continue;
		const QString text = count>1 ? QString("%1 %2").arg(emoji.toHtmlEscaped()).arg(count) : emoji.toHtmlEscaped();
		// Every reaction is a table cell: a cell is the only inline element
		// which Qt's rich text engine draws a border and a background for.
		const QString css = ownEmojis.contains(emoji)
			? QString("%1 %2").arg(MSMC_MARK_REACTION,MSMC_MARK_REACTION_OWN) : QString(MSMC_MARK_REACTION);
		cells.append(QString("<td class=\"%1\">&nbsp;%2&nbsp;</td>").arg(css,text));
	}

	if (cells.isEmpty())
		return QString();

	if (ACanReact)
	{
		// The plus chip opens the reaction palette. It is only added to the
		// row of the existing reactions, an empty message stays clean.
		QUrl url;
		url.setScheme(QString::fromLatin1(REACTIONS_SCHEME));
		url.setPath(AMessageId);
		cells.append(QString("<td class=\"%1 %2\"><a href=\"%3\">&nbsp;&#xFF0B;&nbsp;</a></td>")
			.arg(MSMC_MARK_REACTION,MSMC_MARK_REACTION_ADD,QString::fromLatin1(url.toEncoded())));
	}

	// The reactions open their own line inside the message cell, after the
	// copyable body bounds, so they are not copied with the message text.
	return QString("<table class=\"%1\" cellspacing=\"3\" cellpadding=\"0\"><tr>%2</tr></table>")
		.arg(MSMC_MARK_REACTIONS,cells.join(QString()));
}

IMessageWindow *MessageReactions::windowForStyleWidget(QWidget *AStyleWidget) const
{
	if (AStyleWidget == NULL)
		return NULL;

	if (FMessageWidgets)
	{
		foreach (IMessageChatWindow *window, FMessageWidgets->chatWindows())
			if (window->viewWidget()!=NULL && window->viewWidget()->styleWidget()==AStyleWidget)
				return window;
	}

	if (FMultiUserChats)
	{
		foreach(IMultiUserChatWindow *window, FMultiUserChats->multiChatWindows())
			if (window->viewWidget()!=NULL && window->viewWidget()->styleWidget()==AStyleWidget)
				return window;
	}

	return NULL;
}

QString MessageReactions::chatKeyForStyleWidget(QWidget *AStyleWidget) const
{
	IMessageWindow *window = windowForStyleWidget(AStyleWidget);
	return window!=NULL ? chatKeyForWindow(window) : QString();
}

QString MessageReactions::chatKeyForWindow(IMessageWindow *AWindow) const
{
	return AWindow!=NULL ? chatKey(AWindow->streamJid(),AWindow->contactJid()) : QString();
}

bool MessageReactions::isGroupChatWindow(IMessageWindow *AWindow)
{
	return AWindow!=NULL && qobject_cast<IMultiUserChatWindow *>(AWindow->instance())!=NULL;
}

QString MessageReactions::ownSenderId(IMessageWindow *AWindow) const
{
	if (AWindow == NULL)
		return QString();
	if (isGroupChatWindow(AWindow) && FMultiUserChats!=NULL)
	{
		// In a room the occupant nickname is the identity of the reactions.
		IMultiUserChat *chat = FMultiUserChats->findMultiUserChat(AWindow->streamJid(),AWindow->contactJid());
		if (chat!=NULL && !chat->nickname().isEmpty())
			return chat->nickname();
	}
	return AWindow->streamJid().pBare();
}

IMessageWindow *MessageReactions::windowForViewWidget(IMessageViewWidget *AWidget) const
{
	if (AWidget == NULL)
		return NULL;
	if (FMessageWidgets)
	{
		foreach (IMessageChatWindow *window, FMessageWidgets->chatWindows())
			if (window->viewWidget() == AWidget)
				return window;
	}
	if (FMultiUserChats)
	{
		foreach (IMultiUserChatWindow *window, FMultiUserChats->multiChatWindows())
			if (window->viewWidget() == AWidget)
				return window;
	}
	return NULL;
}

QString MessageReactions::newAnchorToken()
{
	FTokenSeed++;
	return reactionAnchorToken(FTokenSeed);
}

void MessageReactions::pruneAnchors()
{
	for (int i=FAnchors.count()-1; i>=0; --i)
		if (FAnchors.at(i).browser.isNull())
			FAnchors.removeAt(i);
}

void MessageReactions::patchReactions(QTextBrowser *ABrowser, const QString &AMessageId, const QString &AChatKey, const QString &AOwnSenderId)
{
	if (ABrowser==NULL || ABrowser->document()==NULL || AMessageId.isEmpty())
		return;

	QScrollBar *scrollBar = ABrowser->verticalScrollBar();
	const bool atBottom = scrollBar->value() >= scrollBar->maximum()-2;
	const int scrollValue = scrollBar->value();
	bool changed = false;

	for (int i=FAnchors.count()-1; i>=0; --i)
	{
		const ReactionAnchor &anchor = FAnchors.at(i);
		if (anchor.browser.isNull())
		{
			FAnchors.removeAt(i);
			continue;
		}
		if (anchor.browser.data()!=ABrowser || anchor.messageId!=AMessageId)
			continue;

		const QString html = isEnabled() ? reactionHtml(AChatKey,AMessageId,AOwnSenderId,!anchor.outgoing) : QString();
		QTextDocument *document = ABrowser->document();
		QTextCursor found = document->find(anchor.token);
		if (found.isNull())
		{
			// The message was trimmed out of the document or the whole content
			// was rendered again: the anchor is not usable anymore.
			FAnchors.removeAt(i);
			continue;
		}

		const int position = found.selectionEnd();
		QTextFrame *frame = reactionFrameAt(document,position);
		if (frame != NULL)
		{
			QTextCursor range(document);
			range.setPosition(frame->firstPosition());
			range.setPosition(frame->lastPosition()+1,QTextCursor::KeepAnchor);
			range.removeSelectedText();
		}
		if (!html.isEmpty())
		{
			QTextCursor insert(document);
			insert.setPosition(position);
			insert.insertHtml(html);
		}
		changed = true;
	}

	if (changed)
	{
		// Keep the view where the user left it, unless it was stuck to the
		// bottom before the line was added or removed.
		if (atBottom)
			scrollBar->setValue(scrollBar->maximum());
		else
			scrollBar->setValue(scrollValue);
	}
}

void MessageReactions::patchChat(const Jid &AStreamJid, const Jid &AContactJid, const QString &AMessageId)
{
	if (AMessageId.isEmpty())
		return;

	const QString key = chatKey(AStreamJid,AContactJid);

	if (FMessageWidgets)
	{
		foreach (IMessageChatWindow *window, FMessageWidgets->chatWindows())
			if (window->viewWidget()!=NULL && chatKeyForWindow(window)==key)
				patchReactions(qobject_cast<QTextBrowser *>(window->viewWidget()->styleWidget()),AMessageId,key,ownSenderId(window));
	}

	if (FMultiUserChats)
	{
		foreach (IMultiUserChatWindow *window, FMultiUserChats->multiChatWindows())
			if (window->viewWidget()!=NULL && chatKeyForWindow(window)==key)
				patchReactions(qobject_cast<QTextBrowser *>(window->viewWidget()->styleWidget()),AMessageId,key,ownSenderId(window));
	}
}

void MessageReactions::refreshOpenWindows()
{
	loadState();

	QList< QPair<QTextBrowser *, QString> > targets;
	foreach (const ReactionAnchor &anchor, FAnchors)
		if (!anchor.browser.isNull())
			targets.append(qMakePair(anchor.browser.data(),anchor.messageId));

	for (int i=0; i<targets.count(); i++)
	{
		QTextBrowser *browser = targets.at(i).first;
		const QString messageId = targets.at(i).second;
		IMessageWindow *window = windowForStyleWidget(browser);
		patchReactions(browser,messageId,window!=NULL ? chatKeyForWindow(window) : QString(),
			window!=NULL ? ownSenderId(window) : QString());
	}
}

void MessageReactions::onOptionsChanged(const OptionsNode &ANode)
{
	if (ANode.path() != QString(OPV_MESSAGES_REACTIONSENABLED))
		return;

	updateDiscoFeature();
	refreshOpenWindows();
}

QStringList MessageReactions::recentReactions() const
{
	if (!FRecent.isEmpty())
		return FRecent;
	// The starting palette, replaced by the most recently used reactions.
	return QStringList() << QString::fromUtf8("👍") << QString::fromUtf8("❤️")
		<< QString::fromUtf8("😂") << QString::fromUtf8("😮") << QString::fromUtf8("😢")
		<< QString::fromUtf8("😡") << QString::fromUtf8("🎉") << QString::fromUtf8("👀");
}

void MessageReactions::rememberRecentReaction(const QString &AEmoji)
{
	if (AEmoji.isEmpty())
		return;
	FRecent.removeAll(AEmoji);
	FRecent.prepend(AEmoji);
	while (FRecent.count() > REACTIONS_RECENTCOUNT)
		FRecent.removeLast();
	scheduleStateSave();
}

bool MessageReactions::messageAtPosition(IMessageViewWidget *AWidget, const QPoint &APosition, QString &AMessageId, bool &AOutgoing) const
{
	AMessageId.clear();
	AOutgoing = false;
	if (AWidget==NULL || AWidget->instance()==NULL)
		return false;

	QTextBrowser *browser = qobject_cast<QTextBrowser *>(AWidget->styleWidget());
	if (browser==NULL || browser->document()==NULL)
		return false;

	const QPoint point = browser->mapFromGlobal(AWidget->instance()->mapToGlobal(APosition));
	const QTextCursor click = browser->cursorForPosition(point);
	QTextDocument *document = browser->document();

	// The click may land in a nested frame (the reaction chips themselves):
	// climb to the top level frame of the content, the anchor belongs to it.
	const QTextFrame *clickFrame = document->frameAt(click.position());
	while (clickFrame!=NULL && clickFrame->parentFrame()!=NULL && clickFrame->parentFrame()!=document->rootFrame())
		clickFrame = clickFrame->parentFrame();

	for (int i=0; i<FAnchors.count(); i++)
	{
		const ReactionAnchor &anchor = FAnchors.at(i);
		if (anchor.browser.data() != browser)
			continue;

		QTextCursor found = document->find(anchor.token);
		if (found.isNull())
			continue;

		// The chat style renders every message as a table: the clicked message
		// is the one whose frame contains the anchor. The plain style has no
		// tables, there the anchor shares the text block with the message.
		const QTextFrame *anchorFrame = document->frameAt(found.selectionEnd());
		while (anchorFrame!=NULL && anchorFrame->parentFrame()!=NULL && anchorFrame->parentFrame()!=document->rootFrame())
			anchorFrame = anchorFrame->parentFrame();
		if ((clickFrame!=document->rootFrame() && clickFrame==anchorFrame) || found.block()==click.block())
		{
			AMessageId = anchor.messageId;
			AOutgoing = anchor.outgoing;
			return true;
		}
	}
	return false;
}

QString MessageReactions::targetIdForMessage(const QString &AChatKey, const QString &AMessageId) const
{
	// The peers may have asked for the <origin-id/> of the message, the
	// document anchor is bound to the stanza id.
	QHash<QString, QHash<QString, QString> >::const_iterator chat = FAliases.constFind(AChatKey);
	if (chat != FAliases.constEnd())
	{
		for (QHash<QString, QString>::const_iterator it=chat->constBegin(); it!=chat->constEnd(); ++it)
			if (it.value() == AMessageId)
				return it.key();
	}
	return AMessageId;
}

QStringList MessageReactions::ownReactions(const QString &AChatKey, const QString &AMessageId, const QString &AOwnSenderId) const
{
	QHash<QString, QHash<QString, MessageEntry> >::const_iterator chat = FReactions.constFind(AChatKey);
	if (chat == FReactions.constEnd())
		return QStringList();
	QHash<QString, MessageEntry>::const_iterator message = chat->constFind(AMessageId);
	if (message == chat->constEnd())
		return QStringList();
	return message->senders.value(AOwnSenderId);
}

void MessageReactions::watchWindow(IMessageWindow *AWindow)
{
	if (AWindow!=NULL && AWindow->viewWidget()!=NULL && AWindow->viewWidget()->instance()!=NULL)
		connect(AWindow->viewWidget()->instance(),SIGNAL(viewContextMenu(const QPoint &, Menu *)),
			this,SLOT(onViewContextMenu(const QPoint &, Menu *)),Qt::UniqueConnection);
}

void MessageReactions::onChatWindowCreated(IMessageChatWindow *AWindow)
{
	watchWindow(AWindow);
}

void MessageReactions::onMultiChatWindowCreated(IMultiUserChatWindow *AWindow)
{
	watchWindow(AWindow);
}

void MessageReactions::onViewContextMenu(const QPoint &APosition, Menu *AMenu)
{
	IMessageViewWidget *view = qobject_cast<IMessageViewWidget *>(sender());
	if (view==NULL || AMenu==NULL || !isEnabled())
		return;

	IMessageWindow *window = windowForViewWidget(view);
	QString messageId;
	bool outgoing = false;
	if (window==NULL || !messageAtPosition(view,APosition,messageId,outgoing) || messageId.isEmpty())
		return;

	// A reaction to an own message is not offered: the reaction of the user is
	// drawn in the same row anyway.
	if (outgoing)
		return;

	addReactionMenu(AMenu,window,messageId,true);
}

void MessageReactions::addReactionMenu(Menu *AMenu, IMessageWindow *AWindow, const QString &AMessageId, bool AAsSubmenu)
{
	if (AMenu==NULL || AWindow==NULL || AMessageId.isEmpty())
		return;

	FMenuWindow = AWindow->instance();
	FMenuMessageId = AMessageId;

	Menu *menu = AMenu;
	if (AAsSubmenu)
	{
		menu = new Menu(AMenu);
		menu->setTitle(tr("Reactions"));
		AMenu->addAction(menu->menuAction(),AG_MWVWCM_REACTIONS);
	}

	const QStringList own = ownReactions(chatKeyForWindow(AWindow),AMessageId,ownSenderId(AWindow));
	foreach (const QString &emoji, recentReactions())
	{
		Action *action = new Action(menu);
		action->setText(own.contains(emoji) ? emoji+QString::fromUtf8("  ✓") : emoji);
		action->setData(Action::DR_Parametr1,emoji);
		connect(action,SIGNAL(triggered(bool)),SLOT(onReactionActionTriggered()));
		menu->addAction(action,AG_MWVWCM_REACTIONS);
	}

	Action *custom = new Action(menu);
	custom->setText(tr("More reactions…"));
	connect(custom,SIGNAL(triggered(bool)),SLOT(onCustomReactionTriggered()));
	menu->addAction(custom,AG_MWVWCM_REACTIONS+1);

	Action *remove = new Action(menu);
	remove->setText(tr("Remove my reaction"));
	remove->setEnabled(!own.isEmpty());
	connect(remove,SIGNAL(triggered(bool)),SLOT(onRemoveReactionTriggered()));
	menu->addAction(remove,AG_MWVWCM_REACTIONS+2);
}

void MessageReactions::onReactionActionTriggered()
{
	Action *action = qobject_cast<Action *>(sender());
	IMessageWindow *window = findWindowForPage(FMenuWindow.data());
	if (action==NULL || window==NULL || FMenuMessageId.isEmpty())
		return;

	const QString emoji = action->data(Action::DR_Parametr1).toString();
	QStringList emojis = ownReactions(chatKeyForWindow(window),FMenuMessageId,ownSenderId(window));
	if (!emoji.isEmpty() && !emojis.contains(emoji))
		emojis.append(emoji);
	sendReaction(window,FMenuMessageId,emojis);
}

void MessageReactions::onCustomReactionTriggered()
{
	IMessageWindow *window = findWindowForPage(FMenuWindow.data());
	if (window==NULL || FMenuMessageId.isEmpty())
		return;

	// The dialog is owned by the chat window: a parentless modal dialog can be
	// pushed below the main window and then blocks the whole application.
	const QString emoji = ReactionPickerDialog::selectEmoji(window->instance());
	if (emoji.isEmpty())
		return;

	QStringList emojis = ownReactions(chatKeyForWindow(window),FMenuMessageId,ownSenderId(window));
	if (!emojis.contains(emoji))
		emojis.append(emoji);
	sendReaction(window,FMenuMessageId,emojis);
}

void MessageReactions::onRemoveReactionTriggered()
{
	IMessageWindow *window = findWindowForPage(FMenuWindow.data());
	if (window!=NULL && !FMenuMessageId.isEmpty())
		sendReaction(window,FMenuMessageId,QStringList());
}

IMessageWindow *MessageReactions::findWindowForPage(QWidget *APage) const
{
	if (APage == NULL)
		return NULL;
	if (FMessageWidgets)
	{
		foreach (IMessageChatWindow *window, FMessageWidgets->chatWindows())
			if (window->instance() == APage)
				return window;
	}
	if (FMultiUserChats)
	{
		foreach (IMultiUserChatWindow *window, FMultiUserChats->multiChatWindows())
			if (window->instance() == APage)
				return window;
	}
	return NULL;
}

void MessageReactions::sendReaction(IMessageWindow *AWindow, const QString &AMessageId, const QStringList &AEmojis)
{
	if (!isEnabled() || FStanzaProcessor==NULL || AWindow==NULL || AMessageId.isEmpty())
		return;
	loadState();

	const QString key = chatKeyForWindow(AWindow);
	const QString ownId = ownSenderId(AWindow);
	const bool groupchat = isGroupChatWindow(AWindow);

	// The stanza is sent directly: it must not be displayed nor processed by
	// the message pipeline, only the peers and the server archive see it.
	Stanza stanza(STANZA_KIND_MESSAGE);
	stanza.setUniqueId();
	stanza.setType(groupchat ? QStringLiteral("groupchat") : QStringLiteral("chat"));
	stanza.setTo(AWindow->contactJid().pBare());
	QDomElement reactions = stanza.addElement("reactions",NS_MESSAGE_REACTIONS);
	reactions.setAttribute("id",targetIdForMessage(key,AMessageId));
	foreach (const QString &emoji, AEmojis)
	{
		QDomElement reaction = stanza.createElement("reaction",NS_MESSAGE_REACTIONS);
		reaction.appendChild(stanza.createTextNode(emoji));
		reactions.appendChild(reaction);
	}
	stanza.addElement("store",NS_MESSAGE_HINTS);

	if (!FStanzaProcessor->sendStanzaOut(AWindow->streamJid(),stanza))
	{
		LOG_STRM_WARNING(AWindow->streamJid(),QString("Failed to send message reactions, to=%1, id=%2")
			.arg(AWindow->contactJid().bare(),AMessageId));
		return;
	}

	// The set is applied immediately; a type=error answer with the id of this
	// stanza restores the previous set of the user.
	PendingSend pending;
	pending.chatKey = key;
	pending.messageId = AMessageId;
	pending.ownSenderId = ownId;
	pending.previous = ownReactions(key,AMessageId,ownId);
	pending.time = QDateTime::currentMSecsSinceEpoch();
	FPendingSends.insert(stanza.id(),pending);
	const qint64 limit = QDateTime::currentMSecsSinceEpoch()-REACTIONS_PENDINGSENDTIME;
	for (QHash<QString, PendingSend>::iterator it=FPendingSends.begin(); it!=FPendingSends.end(); )
	{
		if (it.value().time < limit)
			it = FPendingSends.erase(it);
		else
			++it;
	}

	applyReactions(key,AMessageId,ownId,AEmojis);
	patchChat(AWindow->streamJid(),AWindow->contactJid(),AMessageId);
	if (!AEmojis.isEmpty())
		rememberRecentReaction(AEmojis.last());
}

void MessageReactions::revertPendingSend(const Message &AMessage)
{
	QHash<QString, PendingSend>::iterator it = FPendingSends.find(AMessage.id());
	if (it == FPendingSends.end())
		return;

	const PendingSend pending = it.value();
	FPendingSends.erase(it);
	LOG_INFO(QString("Message reactions were rejected by the peer, id=%1").arg(pending.messageId));

	applyReactions(pending.chatKey,pending.messageId,pending.ownSenderId,pending.previous);
	const int separator = pending.chatKey.indexOf('\n');
	if (separator > 0)
		patchChat(Jid(pending.chatKey.left(separator)),Jid(pending.chatKey.mid(separator+1)),pending.messageId);
}

bool MessageReactions::messageViewUrlOpen(int AOrder, IMessageViewWidget *AWidget, const QUrl &AUrl)
{
	Q_UNUSED(AOrder);
	if (AUrl.scheme().compare(QString::fromLatin1(REACTIONS_SCHEME),Qt::CaseInsensitive) != 0)
		return false;

	// The plus chip of the reaction row: open the palette at the cursor.
	const QString messageId = QUrl::fromPercentEncoding(AUrl.path().toLatin1());
	IMessageWindow *window = windowForViewWidget(AWidget);
	if (!isEnabled() || window==NULL || messageId.isEmpty())
		return true;

	Menu *menu = new Menu(AWidget->instance());
	menu->setAttribute(Qt::WA_DeleteOnClose,true);
	addReactionMenu(menu,window,messageId,false);
	menu->popup(QCursor::pos());
	return true;
}

QString MessageReactions::stateFilePath() const
{
	QString dir = Options::filesPath();
	if (dir.isEmpty() && FPluginManager!=NULL)
		dir = FPluginManager->homePath();
	return dir.isEmpty() ? QString() : dir+"/messagereactions.state";
}

void MessageReactions::loadState()
{
	if (FStateLoaded)
		return;
	FStateLoaded = true;

	QFile file(stateFilePath());
	if (!file.open(QFile::ReadOnly))
		return;

	QJsonParseError error;
	QJsonDocument doc = QJsonDocument::fromJson(file.readAll(),&error);
	if (error.error!=QJsonParseError::NoError || !doc.isObject())
	{
		LOG_WARNING(QString("Failed to parse message reactions state: %1").arg(error.errorString()));
		return;
	}

	foreach(const QJsonValue &value, doc.object().value("recent").toArray())
	{
		const QString emoji = value.toString();
		if (!emoji.isEmpty() && !FRecent.contains(emoji))
			FRecent.append(emoji);
	}

	foreach(const QJsonValue &value, doc.object().value("messages").toArray())
	{
		QJsonObject object = value.toObject();
		const QString chat = object.value("chat").toString();
		const QString messageId = object.value("id").toString();
		if (chat.isEmpty() || messageId.isEmpty())
			continue;

		MessageEntry entry;
		entry.time = (qint64)object.value("time").toDouble();
		foreach(const QJsonValue &rvalue, object.value("reactions").toArray())
		{
			QJsonObject reaction = rvalue.toObject();
			const QString sender = reaction.value("sender").toString();
			QStringList emojis;
			foreach(const QJsonValue &evalue, reaction.value("emojis").toArray())
			{
				const QString emoji = evalue.toString();
				if (!emoji.isEmpty() && !emojis.contains(emoji))
					emojis.append(emoji);
			}
			if (sender.isEmpty() || emojis.isEmpty())
				continue;
			entry.senders.insert(sender,emojis);
			foreach (const QString &emoji, emojis)
				if (!entry.emojiOrder.contains(emoji))
					entry.emojiOrder.append(emoji);
		}

		if (!entry.senders.isEmpty())
			FReactions[chat].insert(messageId,entry);
	}
}

void MessageReactions::scheduleStateSave()
{
	// Several reactions may arrive in a burst and the whole state is
	// serialized on every change.
	if (!FSaveTimer.isActive())
		FSaveTimer.start(REACTIONS_SAVEDELAY);
}

void MessageReactions::saveState() const
{
	QString filePath = stateFilePath();
	if (filePath.isEmpty())
		return;

	QJsonArray messages;
	for (QHash<QString, QHash<QString, MessageEntry> >::const_iterator chat=FReactions.constBegin(); chat!=FReactions.constEnd(); ++chat)
	{
		for (QHash<QString, MessageEntry>::const_iterator message=chat->constBegin(); message!=chat->constEnd(); ++message)
		{
			QJsonArray reactions;
			for (QHash<QString, QStringList>::const_iterator sender=message->senders.constBegin(); sender!=message->senders.constEnd(); ++sender)
			{
				QJsonObject reaction;
				reaction.insert("sender",sender.key());
				reaction.insert("emojis",QJsonArray::fromStringList(sender.value()));
				reactions.append(reaction);
			}

			QJsonObject object;
			object.insert("chat",chat.key());
			object.insert("id",message.key());
			object.insert("time",(double)message->time);
			object.insert("reactions",reactions);
			messages.append(object);
		}
	}

	QJsonObject root;
	root.insert("version",1);
	root.insert("recent",QJsonArray::fromStringList(FRecent));
	root.insert("messages",messages);

	QSaveFile file(filePath);
	if (file.open(QFile::WriteOnly))
	{
		file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
		if (!file.commit())
			LOG_WARNING(QString("Failed to save message reactions state to file=%1: %2").arg(filePath,file.errorString()));
	}
	else
	{
		LOG_WARNING(QString("Failed to open message reactions state file=%1: %2").arg(filePath,file.errorString()));
	}
}

void MessageReactions::pruneState()
{
	int total = 0;
	QList< QPair<qint64, QPair<QString, QString> > > sorted;
	for (QHash<QString, QHash<QString, MessageEntry> >::const_iterator chat=FReactions.constBegin(); chat!=FReactions.constEnd(); ++chat)
	{
		for (QHash<QString, MessageEntry>::const_iterator message=chat->constBegin(); message!=chat->constEnd(); ++message)
		{
			total++;
			sorted.append(qMakePair(message->time,qMakePair(chat.key(),message.key())));
		}
	}

	if (total <= REACTIONS_MAXMESSAGES)
		return;

	std::sort(sorted.begin(),sorted.end());
	for (int i=0; i<total-REACTIONS_MAXMESSAGES; i++)
	{
		const QString chat = sorted.at(i).second.first;
		const QString messageId = sorted.at(i).second.second;
		FReactions[chat].remove(messageId);
		if (FReactions.value(chat).isEmpty())
			FReactions.remove(chat);
	}
}

QString MessageReactions::chatKey(const Jid &AStreamJid, const Jid &AContactJid)
{
	return AStreamJid.pBare()+"\n"+AContactJid.pBare();
}
