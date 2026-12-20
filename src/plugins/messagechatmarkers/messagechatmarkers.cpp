#include "messagechatmarkers.h"

#include <definitions/namespaces.h>
#include <definitions/messageeditororders.h>
#include <definitions/messagestylehandlerorders.h>
#include <definitions/messagemarks.h>
#include <definitions/optionnodes.h>
#include <definitions/optionvalues.h>
#include <definitions/optionwidgetorders.h>
#include <utils/logger.h>
#include <utils/options.h>
#include <utils/messageviewrange.h>
#include <utils/messagemarkgate.h>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QFont>
#include <QColor>
#include <QTimer>

// XEP-0333 Chat Markers for one-to-one chats.
//
// Outgoing chat messages are marked with <markable xmlns='urn:xmpp:chat-markers:0'/>
// and the peer answers with <displayed id='...'/> once the message has been
// read. The reverse direction works the same way: a received message carrying
// <markable/> is acknowledged with a <displayed/> marker as soon as the chat
// window is actually shown to the user.
//
// The visible double-check glyph is inserted through the %contentSlot:marks%
// slot of an outgoing message and patched through a registered document
// anchor when the peer confirms it. The marker semantics stay cumulative:
// everything up to the referenced message becomes displayed, not only it.

MessageChatMarkers::MessageChatMarkers()
{
	FPluginManager = NULL;
	FStanzaProcessor = NULL;
	FDiscovery = NULL;
	FMessageProcessor = NULL;
	FMessageWidgets = NULL;
	FMessageContextManager = NULL;
	FMessageStore = NULL;
	FOptionsManager = NULL;
}

MessageChatMarkers::~MessageChatMarkers()
{
	if (FMessageWidgets)
		FMessageWidgets->removeStyleHandler(MSHO_MESSAGECHATMARKERS,this);
	if (FOptionsManager)
		FOptionsManager->removeOptionsDialogHolder(this);
}

void MessageChatMarkers::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("Chat Markers");
	APluginInfo->description = tr("Sends and receives message display notifications (XEP-0333)");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Vacuum-IM";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(STANZAPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(MESSAGEPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(SERVICEDISCOVERY_UUID));
	APluginInfo->dependences.append(QUuid(MESSAGEWIDGETS_UUID));
	APluginInfo->dependences.append(QUuid(OPTIONSMANAGER_UUID));
}

bool MessageChatMarkers::initConnections(IPluginManager *APluginManager, int &AInitOrder)
{
	Q_UNUSED(AInitOrder);

	FPluginManager = APluginManager;

	IPlugin *plugin = APluginManager->pluginInterface("IMessageStore").value(0,NULL);
	if (plugin)
		FMessageStore = qobject_cast<IMessageStore *>(plugin->instance());

	plugin = APluginManager->pluginInterface("IStanzaProcessor").value(0,NULL);
	if (plugin)
	{
		FStanzaProcessor = qobject_cast<IStanzaProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IServiceDiscovery").value(0,NULL);
	if (plugin)
	{
		FDiscovery = qobject_cast<IServiceDiscovery *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IMessageProcessor").value(0,NULL);
	if (plugin)
	{
		FMessageProcessor = qobject_cast<IMessageProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IMessageWidgets").value(0,NULL);
	if (plugin)
	{
		FMessageWidgets = qobject_cast<IMessageWidgets *>(plugin->instance());
		FMessageContextManager = qobject_cast<IMessageDocumentContextManager *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IOptionsManager").value(0,NULL);
	if (plugin)
	{
		FOptionsManager = qobject_cast<IOptionsManager *>(plugin->instance());
	}

	return FStanzaProcessor!=NULL && FMessageProcessor!=NULL && FMessageWidgets!=NULL;
}

bool MessageChatMarkers::initObjects()
{
	if (FDiscovery)
	{
		IDiscoFeature dfeature;
		dfeature.var = NS_MESSAGE_MARKERS;
		dfeature.active = true;
		dfeature.name = tr("Chat Markers");
		dfeature.description = tr("Supports the exchanging of the information about the displayed messages");
		FDiscovery->insertDiscoFeature(dfeature);
	}
	if (FMessageProcessor)
	{
		FMessageProcessor->insertMessageEditor(MEO_DEFAULT,this);
	}
	if (FMessageWidgets)
	{
		FMessageWidgets->insertStyleHandler(MSHO_MESSAGECHATMARKERS,this);
		connect(FMessageWidgets->instance(),SIGNAL(chatWindowCreated(IMessageChatWindow *)),SLOT(onChatWindowCreated(IMessageChatWindow *)));
		connect(FMessageWidgets->instance(),SIGNAL(tabWindowCreated(IMessageTabWindow *)),SLOT(onTabWindowCreated(IMessageTabWindow *)));
		foreach(IMessageTabWindow *tabWindow, FMessageWidgets->tabWindows())
			onTabWindowCreated(tabWindow);
	}
	return true;
}

bool MessageChatMarkers::initSettings()
{
	Options::setDefaultValue(OPV_MESSAGES_CHATMARKERSENABLED,true);

	if (FOptionsManager)
	{
		FOptionsManager->insertOptionsDialogHolder(this);
	}

	return true;
}

QMultiMap<int, IOptionsDialogWidget *> MessageChatMarkers::optionsDialogWidgets(const QString &ANodeId, QWidget *AParent)
{
	QMultiMap<int, IOptionsDialogWidget *> widgets;
	if (FOptionsManager && ANodeId==OPN_MESSAGES)
	{
		widgets.insert(OWO_MESSAGES_CHATMARKERSENABLED, FOptionsManager->newOptionsDialogWidget(Options::node(OPV_MESSAGES_CHATMARKERSENABLED),tr("Send read receipts when messages are displayed"),AParent));
	}
	return widgets;
}

bool MessageChatMarkers::messageReadWrite(int AOrder, const Jid &AStreamJid, Message &AMessage, int ADirection)
{
	Q_UNUSED(AOrder);

	if (ADirection == IMessageProcessor::DirectionOut)
	{
		if (isOutgoingMarkable(AStreamJid,AMessage))
		{
			// A chat marker is always for a stanza id, so one has to be present.
			if (AMessage.id().isEmpty())
				AMessage.setRandomId();
			AMessage.stanza().addElement("markable",NS_MESSAGE_MARKERS);
			LOG_STRM_DEBUG(AStreamJid,QString("Chat marker requested, to=%1, id=%2").arg(AMessage.to(),AMessage.id()));
			emit messageMarkableRequested(AStreamJid,AMessage);
			AMessage.setData(MDR_MESSAGE_DISPLAYED_STATE,IMessageStore::DisplayMarkable);
		}
	}
	else
	{
		QDomElement displayedElem = AMessage.stanza().firstElement("displayed",NS_MESSAGE_MARKERS);
		if (!displayedElem.isNull())
		{
			if (isIncomingDisplayed(AStreamJid,AMessage))
			{
				QString messageId = displayedElem.attribute("id");
				emit messageDisplayedReceived(AStreamJid,messageId,AMessage.fromJid());
				showDisplayedMarker(AStreamJid,messageId,AMessage.fromJid());
			}
		}
		else if (isIncomingMarkable(AStreamJid,AMessage))
		{
			LOG_STRM_DEBUG(AStreamJid,QString("Chat marker pending, from=%1, id=%2").arg(AMessage.from(),AMessage.id()));
			AMessage.setData(MDR_MESSAGE_DISPLAYED_STATE,IMessageStore::DisplayMarkable);
			FPendingHints.insert(chatKey(AStreamJid,AMessage.fromJid()),AMessage.id());
		}
	}
	return false;
}

bool MessageChatMarkers::messageStyleContentInsert(int AOrder, QWidget *AWidget, const QString &AHtml, QString &AModifiedHtml, const IMessageStyleContentOptions &AOptions)
{
	Q_UNUSED(AHtml);
	Q_UNUSED(AModifiedHtml);
	Q_UNUSED(AOptions);

	if (AOrder != MSHO_MESSAGECHATMARKERS)
		return false;

	if (AWidget == NULL)
		return true;

	// The chat window is being rendered, so messages which are visible now
	// can be acknowledged as displayed to the sender. The pending marker is
	// taken from the store (so it survives a restart); the in-memory hint only
	// covers a live stanza whose row is still in the writer queue.
	IMessageChatWindow *window = findChatWindow(AWidget);
	if (window != NULL && isChatWindowDisplayed(window))
	{
		const QString key = chatKey(window->streamJid(),window->contactJid());
		const bool pending = FPendingHints.contains(key) ||
			(FMessageStore != NULL && !FMessageStore->pendingMarkerId(window->streamJid(),window->contactJid()).isEmpty());
		if (pending)
		{
			QPointer<QWidget> page = window->instance();
			QTimer::singleShot(0,this,[this,page]() {
				if (page != NULL)
				{
					IMessageChatWindow *window = qobject_cast<IMessageChatWindow *>(page.data());
					if (window != NULL)
						flushDisplayedMarkers(window);
				}
			});
		}
	}
	return true;
}

QString MessageChatMarkers::messageStyleContentSlot(int AOrder, QWidget *AWidget, const QString &ASlotName, bool ASlotInTemplate, const IMessageStyleContentOptions &AOptions)
{
	if (AOrder != MSHO_MESSAGECHATMARKERS || !ASlotInTemplate || ASlotName != MSM_CONTENT_SLOT_MARKS)
		return QString();

	if (AWidget == NULL
		|| !isEnabled()
		|| AOptions.kind != IMessageStyleContentOptions::KindMessage
		|| AOptions.direction != IMessageStyleContentOptions::DirectionOut
		|| AOptions.messageId.isEmpty())
		return QString();

	if (qobject_cast<QTextBrowser *>(AWidget) == NULL)
		return QString();

	// Only messages which requested a marker get the invisible token; the
	// displayed glyph is applied by a deferred pass once the content is in
	// the style document. The state comes from the store row (or the live
	// editor's data role), never from a side JSON file.
	if (AOptions.displayedState < IMessageStore::DisplayMarkable)
		return QString();

	// Register the boundary before insertion so a late displayed marker can
	// find this message's token inside its own range of the document.
	if (FMessageContextManager)
	{
		QTextBrowser *browser = qobject_cast<QTextBrowser *>(AWidget);
		MessageDocumentContext context;
		if (FMessageContextManager->beginMessageContext(browser->document(),context))
		{
			for (QHash<QString, MessageDocumentContext>::iterator it=FMarkContexts.begin(); it!=FMarkContexts.end(); )
			{
				if (!FMessageContextManager->isMessageContextValid(it.value()) || it.key()==AOptions.messageId)
					it = FMarkContexts.erase(it);
				else
					++it;
			}
			while (FMarkContexts.count() >= 2000)
				FMarkContexts.remove(FMarkContexts.constBegin().key());
			FMarkContexts.insert(AOptions.messageId,context);
		}
	}

	if (AOptions.displayedState == IMessageStore::Displayed)
	{
		QPointer<QWidget> widget = AWidget;
		QString messageId = AOptions.messageId;
		QTimer::singleShot(0,this,[this,widget,messageId]() {
			QTextBrowser *browser = qobject_cast<QTextBrowser *>(widget.data());
			if (browser != NULL)
				patchDisplayedMarker(browser,messageId);
		});
		FPatchedDisplayed.insert(AOptions.messageId);
	}
	// No placeholder is inserted: a late displayed marker writes the glyph
	// directly at the message's marks position through its anchor.
	return QString();
}

bool MessageChatMarkers::isEnabled() const
{
	return Options::node(OPV_MESSAGES_CHATMARKERSENABLED).value().toBool();
}

bool MessageChatMarkers::isOutgoingMarkable(const Jid &AStreamJid, const Message &AMessage) const
{
	// Only one-to-one chat messages with visible content request a marker.
	if (!isEnabled() || !isOneToOneMarkEligible(AStreamJid,AMessage,false))
		return false;

	// Chat markers themselves never request anything again.
	if (!AMessage.stanza().firstElement("received",NS_MESSAGE_RECEIPTS).isNull())
		return false;

	if (!AMessage.stanza().firstElement("markable",NS_MESSAGE_MARKERS).isNull()
		|| !AMessage.stanza().firstElement("displayed",NS_MESSAGE_MARKERS).isNull())
		return false;

	// Do not bother the peers which are known not to support the feature.
	return isSupportedByContact(AStreamJid,AMessage.toJid());
}

bool MessageChatMarkers::isIncomingMarkable(const Jid &AStreamJid, const Message &AMessage) const
{
	// Only one-to-one chat messages with visible content and an id can be
	// acknowledged with a chat marker.
	if (!isEnabled() || !isOneToOneMarkEligible(AStreamJid,AMessage,true))
		return false;

	if (AMessage.id().isEmpty())
		return false;

	// Only messages which explicitly ask for a displayed marker are tracked.
	return !AMessage.stanza().firstElement("markable",NS_MESSAGE_MARKERS).isNull();
}

bool MessageChatMarkers::isIncomingDisplayed(const Jid &AStreamJid, const Message &AMessage) const
{
	// Groupchat markers are not supported yet.
	if (AMessage.type()==Message::GroupChat || AMessage.type()==Message::Error)
		return false;

	// Markers from our own resources are not read confirmations.
	if (AStreamJid.isValid() && AMessage.fromJid().pBare()==AStreamJid.pBare())
		return false;
	if (!AMessage.stanza().firstElement("sent",NS_MESSAGE_CARBONS).isNull()
		|| !AMessage.stanza().firstElement("received",NS_MESSAGE_CARBONS).isNull())
		return false;

	return !AMessage.stanza().firstElement("displayed",NS_MESSAGE_MARKERS).attribute("id").isEmpty();
}

bool MessageChatMarkers::isSupportedByContact(const Jid &AStreamJid, const Jid &AContactJid) const
{
	if (FDiscovery && AContactJid.isValid())
	{
		IDiscoInfo info = FDiscovery->discoInfo(AStreamJid,AContactJid);
		if (!info.features.isEmpty())
			return info.features.contains(NS_MESSAGE_MARKERS);

		// The capabilities are not known yet: ask once and allow the first
		// message, the following ones will be limited by the disco info.
		QString key = AStreamJid.pBare()+"\n"+AContactJid.pBare();
		if (!FRequestedDisco.contains(key))
		{
			FRequestedDisco.insert(key);
			FDiscovery->requestDiscoInfo(AStreamJid,AContactJid);
		}
	}
	return true;
}

void MessageChatMarkers::sendDisplayedMarker(const Jid &AStreamJid, const Jid &AContactJid, const QString &AMessageId)
{
	if (FStanzaProcessor==NULL || AMessageId.isEmpty())
		return;

	Stanza marker(STANZA_KIND_MESSAGE);
	marker.setUniqueId().setTo(AContactJid.full());
	marker.addElement("displayed",NS_MESSAGE_MARKERS).setAttribute("id",AMessageId);
	// Sent directly, so the marker is not duplicated or displayed anywhere.
	if (FStanzaProcessor->sendStanzaOut(AStreamJid,marker))
	{
		LOG_STRM_DEBUG(AStreamJid,QString("Chat marker sent, to=%1, id=%2").arg(AContactJid.full(),AMessageId));
		emit messageDisplayedSent(AStreamJid,AMessageId,AContactJid);
	}
	else
	{
		LOG_STRM_WARNING(AStreamJid,QString("Failed to send chat marker, to=%1, id=%2").arg(AContactJid.full(),AMessageId));
	}
}

void MessageChatMarkers::showDisplayedMarker(const Jid &AStreamJid, const QString &AMessageId, const Jid &AContactJid)
{
	if (!isEnabled() || AMessageId.isEmpty())
		return;

	// The store row is authoritative: a displayed marker is cumulative and
	// updates every earlier row of this conversation, even with no window
	// open. The next history render restores the glyphs from those rows.
	if (FMessageStore != NULL)
		FMessageStore->setMessageDisplayed(AStreamJid,AContactJid,AMessageId,
			IMessageStore::Displayed,QDateTime::currentDateTime());

	IMessageChatWindow *window = FMessageWidgets!=NULL ? FMessageWidgets->findChatWindow(AStreamJid,AContactJid,false) : NULL;
	if (window == NULL || window->viewWidget()==NULL)
	{
		LOG_STRM_INFO(AStreamJid,QString("Chat marker received with no chat window open, from=%1, id=%2").arg(AContactJid.full(),AMessageId));
		return;
	}

	QTextBrowser *browser = qobject_cast<QTextBrowser *>(window->viewWidget()->styleWidget());
	if (browser == NULL)
	{
		// Not a document-based style (e.g. a web view engine): display the
		// confirmation as a plain status line.
		IMessageStyleContentOptions options;
		options.kind = IMessageStyleContentOptions::KindStatus;
		options.direction = IMessageStyleContentOptions::DirectionOut;
		options.time = QDateTime::currentDateTime();
		QString html = QString("<span style=\"color:#1e8e3e;font-weight:bold;\">&#10004;&#10004;</span>&nbsp;<span>%1</span>")
			.arg(tr("Displayed").toHtmlEscaped());
		window->viewWidget()->appendHtml(html,options);
		return;
	}

	// Only the rows which are now displayed and have a visible token get a
	// glyph; an id painted earlier (an older version of a correction whose
	// token was kept in the document) must not be painted a second time.
	QSet<QString> displayedIds;
	if (FMessageStore != NULL)
	{
		const QList<IMessageStoreRecord> rows =
			FMessageStore->loadMessages(AStreamJid,AContactJid,QDateTime(),1000);
		for (const IMessageStoreRecord &row : rows)
			if (row.displayedState == IMessageStore::Displayed)
				displayedIds.insert(row.stanzaId);
	}
	for (const QString &id : FMarkContexts.keys())
	{
		if (displayedIds.contains(id) && !FPatchedDisplayed.contains(id))
		{
			patchDisplayedMarker(browser,id);
			FPatchedDisplayed.insert(id);
		}
	}
}

void MessageChatMarkers::flushDisplayedMarkers(IMessageChatWindow *AWindow)
{
	if (AWindow==NULL || !isEnabled())
		return;

	// The marker is only sent when the chat is really shown to the user.
	if (!isChatWindowDisplayed(AWindow))
		return;

	const Jid stream = AWindow->streamJid();
	const Jid contact = AWindow->contactJid();
	const QString key = chatKey(stream,contact);
	QString messageId = FMessageStore!=NULL ? FMessageStore->pendingMarkerId(stream,contact) : QString();
	if (messageId.isEmpty())
		messageId = FPendingHints.value(key);   // row not committed yet
	if (messageId.isEmpty())
		return;

	sendDisplayedMarker(stream,contact,messageId);
	FPendingHints.remove(key);
	// One watermark for the chat: acknowledging the marker also records that
	// we have read everything up to it, for XEP-0490 and future unread state.
	if (FMessageStore != NULL)
		FMessageStore->setMessageDisplayed(stream,contact,messageId,
			IMessageStore::Displayed,QDateTime::currentDateTime());
}

bool MessageChatMarkers::isChatWindowDisplayed(IMessageChatWindow *AWindow) const
{
	QWidget *page = AWindow!=NULL ? AWindow->instance() : NULL;
	if (page==NULL || !page->isVisible())
		return false;

	// The page is either a window itself or the current tab of its parent.
	QWidget *top = page->window();
	return top!=NULL && top->isVisible() && !top->isMinimized();
}

IMessageChatWindow *MessageChatMarkers::findChatWindow(QWidget *AStyleWidget) const
{
	if (FMessageWidgets!=NULL && AStyleWidget!=NULL)
	{
		foreach(IMessageChatWindow *window, FMessageWidgets->chatWindows())
		{
			if (window->viewWidget()!=NULL && window->viewWidget()->styleWidget()==AStyleWidget)
				return window;
		}
	}
	return NULL;
}

void MessageChatMarkers::onChatWindowCreated(IMessageChatWindow *AWindow)
{
	connect(AWindow->instance(),SIGNAL(tabPageActivated()),SLOT(onChatWindowActivated()));
}

void MessageChatMarkers::onChatWindowActivated()
{
	IMessageChatWindow *window = qobject_cast<IMessageChatWindow *>(sender());
	if (window != NULL)
		flushDisplayedMarkers(window);
}

void MessageChatMarkers::onTabWindowCreated(IMessageTabWindow *AWindow)
{
	connect(AWindow->instance(),SIGNAL(currentTabPageChanged(IMessageTabPage *)),SLOT(onCurrentTabPageChanged(IMessageTabPage *)));
}

void MessageChatMarkers::onCurrentTabPageChanged(IMessageTabPage *APage)
{
	IMessageChatWindow *window = APage!=NULL ? qobject_cast<IMessageChatWindow *>(APage->instance()) : NULL;
	if (window != NULL)
		flushDisplayedMarkers(window);   // checks the store watermark itself
}

QString MessageChatMarkers::chatKey(const Jid &AStreamJid, const Jid &AContactJid)
{
	return AStreamJid.pBare()+"\n"+AContactJid.pBare();
}

void MessageChatMarkers::patchDisplayedMarker(QTextBrowser *ABrowser, const QString &AMessageId) const
{
	if (ABrowser==NULL || AMessageId.isEmpty() || FMessageContextManager==NULL)
		return;
	QTextDocument *document = ABrowser->document();
	const MessageDocumentContext context = FMarkContexts.value(AMessageId);
	int from = -1, to = -1;
	if (!messageMarksRange(document,FMessageContextManager,context,from,to))
		return;
	if (!FMessageContextManager->messageMark(document,context.id,QStringLiteral("displayed")).isNull())
		return;   // already painted

	// Placed right after the first visible mark of this message (the delivery
	// check when there is one), so both glyphs read as a "double check" pair.
	// Only this message's marks region is inspected - no document-wide search
	// and no invisible locator that could collide with an older message.
	// A context captured before an in-place correction patch can be stale; if
	// its region holds no mark at all, do not insert anything - a glyph placed
	// at a block boundary would appear as a stray check on a separate line.
	if (from < 0 || to > document->characterCount())
		return;
	int pos = -1;
	for (int i=from; i<to; ++i)
	{
		const ushort code = document->characterAt(i).unicode();
		// Never insert into the invisible tokens messagecorrect uses to pin
		// content: splitting one makes the later in-place patch lose its slot
		// and leaves the superseded version rendered as a separate message.
		// A low surrogate is the second half of the previous character and
		// must never become an insertion point.
		if (code>=0xDC00 && code<=0xDFFF)
			continue;
		const bool hidden = (code>=0x200B && code<=0x200D)
			|| (code>=0x2060 && code<=0x206F) || code==0xFEFF;
		if (!hidden && code!=0x0009 && !QChar(code).isSpace())
		{
			pos = i+1;
			// The OMEMO padlock is a surrogate pair: inserting between its
			// halves creates two orphan surrogates that paint as missing-
			// glyph diamonds. Move past the whole character.
			if (code>=0xD800 && code<=0xDBFF && pos<to)
			{
				const ushort next = document->characterAt(pos).unicode();
				if (next>=0xDC00 && next<=0xDFFF)
					++pos;
			}
			break;
		}
	}
	if (pos < 0 || pos >= document->characterCount())
		return;
	QTextCursor cursor(document);
	cursor.setPosition(pos);
	cursor.insertHtml(QString("<span class=\"%1\">&#10004;</span>").arg(MSMC_MARK_DISPLAYED));
	FMessageContextManager->registerMessageMark(document,context.id,QStringLiteral("displayed"),pos);
}

