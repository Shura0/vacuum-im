#include "messagereactions.h"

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

#include <definitions/messageeditororders.h>
#include <definitions/messagemarks.h>
#include <definitions/messagestylehandlerorders.h>
#include <definitions/namespaces.h>
#include <definitions/optionnodes.h>
#include <definitions/optionvalues.h>
#include <definitions/optionwidgetorders.h>
#include <interfaces/imultiuserchat.h>
#include <utils/logger.h>

#define REACTIONS_MAXEMOJISPERSTANZA      16
#define REACTIONS_MAXEMOJILENGTH          32
#define REACTIONS_MAXEMOJISINLINE         12
#define REACTIONS_MAXMESSAGES             2000
#define REACTIONS_MAXALIASESPERCHAT       1000
#define REACTIONS_SAVEDELAY               2000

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
		FMessageWidgets->removeStyleHandler(MSHO_MESSAGEREACTIONS,this);
	if (FOptionsManager)
		FOptionsManager->removeOptionsDialogHolder(this);
}

void MessageReactions::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("Message Reactions");
	APluginInfo->description = tr("Shows the reactions of the contacts to the messages (XEP-0444)");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Vacuum-IM";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(MESSAGEPROCESSOR_UUID));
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

	return FMessageProcessor!=NULL && FMessageWidgets!=NULL;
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

	const QString key = chatKeyForStyleWidget(AWidget);
	if (key.isEmpty())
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
	FAnchors.append(anchor);

	return anchor.token + reactionHtml(key,AOptions.messageId);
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

QString MessageReactions::reactionHtml(const QString &AChatKey, const QString &AMessageId) const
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

	QStringList cells;
	foreach (const QString &emoji, message->emojiOrder)
	{
		const int count = counts.value(emoji);
		if (count <= 0 || cells.count() >= REACTIONS_MAXEMOJISINLINE)
			continue;
		const QString text = count>1 ? QString("%1 %2").arg(emoji.toHtmlEscaped()).arg(count) : emoji.toHtmlEscaped();
		// Every reaction is a table cell: a cell is the only inline element
		// which Qt's rich text engine draws a border and a background for.
		cells.append(QString("<td class=\"%1\">&nbsp;%2&nbsp;</td>").arg(MSMC_MARK_REACTION,text));
	}

	if (cells.isEmpty())
		return QString();

	// The reactions open their own line inside the message cell, after the
	// copyable body bounds, so they are not copied with the message text.
	return QString("<table class=\"%1\" cellspacing=\"3\" cellpadding=\"0\"><tr>%2</tr></table>")
		.arg(MSMC_MARK_REACTIONS,cells.join(QString()));
}

QString MessageReactions::chatKeyForStyleWidget(QWidget *AStyleWidget) const
{
	if (AStyleWidget == NULL)
		return QString();

	if (FMessageWidgets)
	{
		foreach (IMessageChatWindow *window, FMessageWidgets->chatWindows())
			if (window->viewWidget()!=NULL && window->viewWidget()->styleWidget()==AStyleWidget)
				return chatKey(window->streamJid(),window->contactJid());
	}

	if (FMultiUserChats)
	{
		foreach(IMultiUserChatWindow *window, FMultiUserChats->multiChatWindows())
			if (window->viewWidget()!=NULL && window->viewWidget()->styleWidget()==AStyleWidget)
				return chatKey(window->streamJid(),window->contactJid());
	}

	return QString();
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

void MessageReactions::patchReactions(QTextBrowser *ABrowser, const QString &AMessageId, const QString &AHtml)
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
		if (!AHtml.isEmpty())
		{
			QTextCursor insert(document);
			insert.setPosition(position);
			insert.insertHtml(AHtml);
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
	const QString html = isEnabled() ? reactionHtml(key,AMessageId) : QString();

	if (FMessageWidgets)
	{
		foreach (IMessageChatWindow *window, FMessageWidgets->chatWindows())
			if (window->viewWidget()!=NULL && chatKey(window->streamJid(),window->contactJid())==key)
				patchReactions(qobject_cast<QTextBrowser *>(window->viewWidget()->styleWidget()),AMessageId,html);
	}

	if (FMultiUserChats)
	{
		foreach (IMultiUserChatWindow *window, FMultiUserChats->multiChatWindows())
			if (window->viewWidget()!=NULL && chatKey(window->streamJid(),window->contactJid())==key)
				patchReactions(qobject_cast<QTextBrowser *>(window->viewWidget()->styleWidget()),AMessageId,html);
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
		const QString key = chatKeyForStyleWidget(browser);
		patchReactions(browser,messageId,isEnabled() ? reactionHtml(key,messageId) : QString());
	}
}

void MessageReactions::onOptionsChanged(const OptionsNode &ANode)
{
	if (ANode.path() != QString(OPV_MESSAGES_REACTIONSENABLED))
		return;

	updateDiscoFeature();
	refreshOpenWindows();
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
