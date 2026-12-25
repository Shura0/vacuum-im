#include "messagecorrect.h"

#include <definitions/namespaces.h>
#include <definitions/messageeditororders.h>
#include <definitions/messagestylehandlerorders.h>
#include <definitions/messagemarks.h>
#include <definitions/optionnodes.h>
#include <definitions/optionvalues.h>
#include <definitions/optionwidgetorders.h>
#include <utils/action.h>
#include <utils/logger.h>
#include <utils/messageviewdocuments.h>
#include <utils/options.h>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextOption>
#include <QFontMetricsF>
#include <QColor>
#include <QKeyEvent>
#include <QTimer>

// XEP-0308 Last Message Correction for one-to-one chats.
//
// An outgoing correction carries <replace xmlns='urn:xmpp:message-correct:0'
// id='...'/> with the stanza id of the shown version of the same message.
// A received correction replaces the text of the referenced message: the
// body of the displayed message is replaced with the corrected body, so
// the conversation does not get an additional message. If the bodies can
// not be located in the document, the whole appended block is moved to the
// place of the old message instead.

// The number of the recent outgoing messages kept in a chat for corrections.
#define MAX_OUTGOING_RECORDS			20
// The maximum number of the displayed contents tracked for one style widget.
#define MAX_CONTENT_SLOTS				500
// The maximum number of the received correction references kept in memory.
#define MAX_CORRECTION_TARGETS			1000
// The maximum number of the message bodies kept for the display patching.
#define MAX_MESSAGE_BODIES				1000


static QString pencilHtml()
{
	return QString("<span class=\"%1\">&#9998;</span>").arg(MSMC_MARK_EDITED);
}


MessageCorrect::MessageCorrect()
{
	FPluginManager = NULL;
	FStanzaProcessor = NULL;
	FDiscovery = NULL;
	FMessageProcessor = NULL;
	FMessageWidgets = NULL;
	FOptionsManager = NULL;
}

MessageCorrect::~MessageCorrect()
{
	if (FMessageProcessor)
		FMessageProcessor->removeMessageEditor(MEO_MESSAGECORRECT,this);
	if (FMessageWidgets)
		FMessageWidgets->removeStyleHandler(MSHO_MESSAGECORRECT,this);
	if (FOptionsManager)
		FOptionsManager->removeOptionsDialogHolder(this);
}

void MessageCorrect::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("Message Correct");
	APluginInfo->description = tr("Allows to edit the sent chat messages (XEP-0308)");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Vacuum-IM";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(STANZAPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(MESSAGEPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(SERVICEDISCOVERY_UUID));
	APluginInfo->dependences.append(QUuid(MESSAGEWIDGETS_UUID));
	APluginInfo->dependences.append(QUuid(OPTIONSMANAGER_UUID));
}

bool MessageCorrect::initConnections(IPluginManager *APluginManager, int &AInitOrder)
{
	Q_UNUSED(AInitOrder);

	FPluginManager = APluginManager;

	IPlugin *plugin = APluginManager->pluginInterface("IStanzaProcessor").value(0,NULL);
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
	}

	plugin = APluginManager->pluginInterface("IOptionsManager").value(0,NULL);
	if (plugin)
	{
		FOptionsManager = qobject_cast<IOptionsManager *>(plugin->instance());
	}

	return FMessageProcessor!=NULL && FMessageWidgets!=NULL;
}

bool MessageCorrect::initObjects()
{
	if (FDiscovery)
	{
		IDiscoFeature dfeature;
		dfeature.var = NS_MESSAGE_CORRECT;
		dfeature.active = true;
		dfeature.name = tr("Message Correct");
		dfeature.description = tr("Supports the editing of the sent chat messages");
		FDiscovery->insertDiscoFeature(dfeature);
	}
	if (FMessageProcessor)
	{
		FMessageProcessor->insertMessageEditor(MEO_MESSAGECORRECT,this);
	}
	if (FMessageWidgets)
	{
		FMessageWidgets->insertStyleHandler(MSHO_MESSAGECORRECT,this);
		connect(FMessageWidgets->instance(),SIGNAL(chatWindowCreated(IMessageChatWindow *)),SLOT(onChatWindowCreated(IMessageChatWindow *)));
		foreach(IMessageChatWindow *window, FMessageWidgets->chatWindows())
			onChatWindowCreated(window);
	}
	return true;
}

bool MessageCorrect::initSettings()
{
	Options::setDefaultValue(OPV_MESSAGES_MESSAGECORRECTENABLED, true);

	if (FOptionsManager)
		FOptionsManager->insertOptionsDialogHolder(this);

	return true;
}

QMultiMap<int, IOptionsDialogWidget *> MessageCorrect::optionsDialogWidgets(const QString &ANodeId, QWidget *AParent)
{
	QMultiMap<int, IOptionsDialogWidget *> widgets;
	if (FOptionsManager && ANodeId==OPN_MESSAGES)
	{
		widgets.insert(OWO_MESSAGES_MESSAGECORRECTENABLED, FOptionsManager->newOptionsDialogWidget(Options::node(OPV_MESSAGES_MESSAGECORRECTENABLED),tr("Allow to edit and correct sent messages"),AParent));
	}
	return widgets;
}

bool MessageCorrect::isEnabled() const
{
	return Options::node(OPV_MESSAGES_MESSAGECORRECTENABLED).value().toBool();
}

bool MessageCorrect::isSupportedByContact(const Jid &AStreamJid, const Jid &AContactJid) const
{
	if (FDiscovery && AContactJid.isValid())
	{
		IDiscoInfo info = FDiscovery->discoInfo(AStreamJid,AContactJid);
		if (!info.features.isEmpty())
			return info.features.contains(NS_MESSAGE_CORRECT);

		// The capabilities are not known yet: ask once and allow the first
		// correction, the following ones will be limited by the disco info.
		QString key = AStreamJid.pBare()+"\n"+AContactJid.pBare();
		if (!FRequestedDisco.contains(key))
		{
			FRequestedDisco.insert(key);
			FDiscovery->requestDiscoInfo(AStreamJid,AContactJid);
		}
	}
	return true;
}

bool MessageCorrect::isOutgoingCorrection(const Jid &AStreamJid, const Message &AMessage) const
{
	// Only a message sent from a chat editor with the editing session for
	// that chat is a candidate for the <replace/> element.
	if (!FEditSessions.contains(chatKey(AStreamJid,AMessage.toJid())))
		return false;
	if (AMessage.body().isEmpty())
		return false;

	// Carbon copies and the elements of other plugins are not corrected.
	if (!AMessage.stanza().firstElement("sent",NS_MESSAGE_CARBONS).isNull()
		|| !AMessage.stanza().firstElement("received",NS_MESSAGE_CARBONS).isNull()
		|| !AMessage.stanza().firstElement("received",NS_MESSAGE_RECEIPTS).isNull()
		|| !AMessage.stanza().firstElement("displayed",NS_MESSAGE_MARKERS).isNull())
		return false;

	// A message being sent never carries <replace/> yet - the candidate
	// is everything that survived the guards above.
	return AMessage.stanza().firstElement("replace",NS_MESSAGE_CORRECT).isNull();
}

bool MessageCorrect::isIncomingCorrection(const Jid &AStreamJid, const Message &AMessage) const
{
	Q_UNUSED(AStreamJid);

	// Group chats and error replies never carry a correction.
	if (AMessage.type()==Message::GroupChat || AMessage.type()==Message::Error)
		return false;
	if (AMessage.body().isEmpty())
		return false;

	// A carbon copy of an own correction is not a received correction.
	if (!AMessage.stanza().firstElement("sent",NS_MESSAGE_CARBONS).isNull()
		|| !AMessage.stanza().firstElement("received",NS_MESSAGE_CARBONS).isNull())
		return false;

	return !AMessage.stanza().firstElement("replace",NS_MESSAGE_CORRECT).isNull();
}

void MessageCorrect::setCorrectionTarget(const QString &AMessageId, const QString &ATargetId)
{
	if (AMessageId.isEmpty() || ATargetId.isEmpty() || AMessageId==ATargetId)
		return;

	FCorrectionTargets.insert(AMessageId,ATargetId);
	FCorrectionOrder.removeAll(AMessageId);
	FCorrectionOrder.append(AMessageId);

	while (FCorrectionOrder.count() > MAX_CORRECTION_TARGETS)
	{
		const QString oldestId = FCorrectionOrder.takeFirst();
		FCorrectionTargets.remove(oldestId);
	}
}

void MessageCorrect::rememberMessageBody(const QString &AMessageId, const QString &ABody)
{
	if (AMessageId.isEmpty() || ABody.isEmpty())
		return;

	FMessageBodies.insert(AMessageId,ABody);
	FMessageBodiesOrder.removeAll(AMessageId);
	FMessageBodiesOrder.append(AMessageId);

	while (FMessageBodiesOrder.count() > MAX_MESSAGE_BODIES)
	{
		const QString oldestId = FMessageBodiesOrder.takeFirst();
		FMessageBodies.remove(oldestId);
	}
}

QString MessageCorrect::chatKey(const Jid &AStreamJid, const Jid &AContactJid) const
{
	return AStreamJid.pBare()+"\n"+AContactJid.full();
}

bool MessageCorrect::messageReadWrite(int AOrder, const Jid &AStreamJid, Message &AMessage, int ADirection)
{
	Q_UNUSED(AOrder);

	if (!isEnabled() || AMessage.type()!=Message::Chat || AMessage.body().isEmpty())
		return false;

	if (ADirection == IMessageProcessor::DirectionOut)
	{
		if (AMessage.id().isEmpty())
			AMessage.setRandomId();

		rememberMessageBody(AMessage.id(),AMessage.body());

		if (isOutgoingCorrection(AStreamJid,AMessage))
		{
			// The message is sent as an edit of the version selected in the
			// editor, so the editing session is consumed on the send. Only
			// the last message version is correctable, so the target is
			// always the most recent record - index bookkeeping does not
			// take part, there is no separate editor work state to desync.
			const QList<OutgoingRecord> records = FOutgoingRecords.value(chatKey(AStreamJid,AMessage.toJid()));
			FEditSessions.remove(chatKey(AStreamJid,AMessage.toJid()));
			if (!records.isEmpty() && isSupportedByContact(AStreamJid,AMessage.toJid()))
			{
				const QString targetId = records.last().messageId;
				// The correction thread keeps one identity: every correction
				// references the id of the original message of the thread
				// (this is how the widespread clients behave), so the chain
				// of the already sent corrections is resolved first.
				QString threadId = targetId;
				while (FCorrectionTargets.contains(threadId))
					threadId = FCorrectionTargets.value(threadId);
				AMessage.stanza().addElement("replace",NS_MESSAGE_CORRECT).setAttribute("id",threadId);
				LOG_STRM_INFO(AStreamJid,QString("[MessageCorrect] correction sent, to=%1, id=%2, replaces=%3").arg(AMessage.to(),AMessage.id(),threadId));
				setCorrectionTarget(AMessage.id(),threadId);
				storeOutgoingRecord(AStreamJid,AMessage,threadId);
			}
			else
			{
				// No record to replace or the contact seems not to support
				// the corrections: the edited text is sent as a usual message.
				LOG_STRM_INFO(AStreamJid,QString("Message correction is not sent, records=%1, sent as a new message").arg(records.count()));
				storeOutgoingRecord(AStreamJid,AMessage,QString());
			}
		}
		else
		{
			// A plain message is remembered so it can be edited later.
			storeOutgoingRecord(AStreamJid,AMessage,QString());
		}
	}
	else if (isIncomingCorrection(AStreamJid,AMessage))
	{
		const QString targetId = AMessage.stanza().firstElement("replace",NS_MESSAGE_CORRECT).attribute("id");
		if (AMessage.id().isEmpty())
			AMessage.setRandomId();
		rememberMessageBody(AMessage.id(),AMessage.body());
		setCorrectionTarget(AMessage.id(),targetId);
		LOG_STRM_INFO(AStreamJid,QString("[MessageCorrect] correction received, from=%1, id=%2, replaces=%3").arg(AMessage.from(),AMessage.id(),targetId));
	}
	else if (!AMessage.id().isEmpty())
	{
		// A plain message is remembered so its body can be replaced when a
		// correction of it is received.
		rememberMessageBody(AMessage.id(),AMessage.body());
	}
	return false;
}

void MessageCorrect::storeOutgoingRecord(const Jid &AStreamJid, const Message &AMessage, const QString &ATargetId)
{
	const QString key = chatKey(AStreamJid,AMessage.toJid());
	QList<OutgoingRecord> &records = FOutgoingRecords[key];

	if (!ATargetId.isEmpty())
	{
		// The corrected message gets the most recent place again, and its
		// current id and text are used by the next correction.
		for (int i=records.count()-1; i>=0; i--)
		{
			if (records.at(i).messageId == ATargetId)
			{
				records.removeAt(i);
				break;
			}
		}
	}

	OutgoingRecord record;
	record.messageId = AMessage.id();
	record.body = AMessage.body();
	records.append(record);

	while (records.count() > MAX_OUTGOING_RECORDS)
		records.removeFirst();
}

IMessageChatWindow *MessageCorrect::findEditWindow(QObject *AEditorInstance) const
{
	if (FMessageWidgets && AEditorInstance!=NULL)
	{
		foreach(IMessageChatWindow *window, FMessageWidgets->chatWindows())
		{
			if (window->editWidget()!=NULL && window->editWidget()->instance()==AEditorInstance)
				return window;
		}
	}
	return NULL;
}

void MessageCorrect::setEditorMessage(IMessageEditWidget *AEditor, const OutgoingRecord &ARecord)
{
	if (AEditor==NULL || AEditor->document()==NULL)
		return;

	AEditor->document()->setPlainText(ARecord.body);
	setEditorCorrectionMode(AEditor,true);
	QTextEdit *editor = AEditor->textEdit();
	if (editor != NULL)
	{
		editor->moveCursor(QTextCursor::End,QTextCursor::MoveAnchor);
		editor->setPlaceholderText(tr("Editing previous message, Esc - cancel"));
	}
}

bool MessageCorrect::startMessageEditing(IMessageEditWidget *AEditor, const QString &AChatKey)
{
	const QList<OutgoingRecord> records = FOutgoingRecords.value(AChatKey);
	if (records.isEmpty() || FEditSessions.contains(AChatKey))
		return false;

	// Only the last message version is correctable, so the editor always
	// gets the most recent record.
	FEditSessions.insert(AChatKey,records.count()-1);
	setEditorMessage(AEditor,records.last());
	LOG_INFO(QString("[MessageCorrect] editing started, chat=%1, id=%2").arg(QString(AChatKey).replace("\n","|"),records.last().messageId));
	return true;
}

void MessageCorrect::cancelMessageEditing(IMessageEditWidget *AEditor, const QString &AChatKey)
{
	FEditSessions.remove(AChatKey);
	setEditorCorrectionMode(AEditor,false);
	if (AEditor != NULL)
	{
		QTextEdit *editor = AEditor->textEdit();
		if (editor != NULL)
			editor->setPlaceholderText(QString());
		if (AEditor->document() != NULL)
			AEditor->document()->setPlainText(QString());
	}
}

void MessageCorrect::setEditorCorrectionMode(IMessageEditWidget *AEditor, bool AOn)
{
	QTextEdit *editor = AEditor!=NULL ? AEditor->textEdit() : NULL;
	if (editor == NULL)
		return;

	// The correction marker for the user: while the editor shows a previous
	// message its field is highlighted and its text is italic. The previous
	// look is stored on the editor itself and is restored when the editing
	// session ends, whatever way it ended.
	static const char *savedStyleProperty = "correctionSavedStyleSheet";
	if (AOn)
	{
		if (!editor->property(savedStyleProperty).isValid())
		{
			editor->setProperty(savedStyleProperty,editor->styleSheet());
			editor->setStyleSheet("background-color: #FFF59C; font-style: italic;");
		}
	}
	else
	{
		const QVariant saved = editor->property(savedStyleProperty);
		if (saved.isValid())
		{
			editor->setProperty(savedStyleProperty,QVariant());
			editor->setStyleSheet(saved.toString());
		}
	}
}

bool MessageCorrect::messageStyleContentInsert(int AOrder, QWidget *AWidget, const QString &AHtml, QString &AModifiedHtml, const IMessageStyleContentOptions &AOptions)
{
	Q_UNUSED(AWidget); Q_UNUSED(AHtml); Q_UNUSED(AModifiedHtml); Q_UNUSED(AOptions);
	return AOrder == MSHO_MESSAGECORRECT;
}

QString MessageCorrect::messageStyleContentSlot(int AOrder, QWidget *AWidget, const QString &ASlotName, bool ASlotInTemplate, const IMessageStyleContentOptions &AOptions)
{
	Q_UNUSED(ASlotInTemplate);
	if (AOrder != MSHO_MESSAGECORRECT || ASlotName != MSM_CONTENT_SLOT_MARKS || AWidget == NULL)
		return QString();

	// The per-row renderer aligns the marks run from the visible glyph itself.
	return AOptions.edited ? pencilHtml() : QString();
}

void MessageCorrect::onChatWindowCreated(IMessageChatWindow *AWindow)
{
	if (AWindow!=NULL && AWindow->editWidget()!=NULL)
	{
		QObject *editor = AWindow->editWidget()->instance();
		const bool keyConnected = connect(editor,SIGNAL(keyEventReceived(QKeyEvent *,bool &)),SLOT(onEditorKeyEvent(QKeyEvent *,bool &)));
		const bool menuConnected = connect(editor,SIGNAL(contextMenuRequested(const QPoint &,Menu *)),SLOT(onEditorContextMenuRequested(const QPoint &,Menu *)));
		const bool sentConnected = connect(editor,SIGNAL(messageSent()),SLOT(onEditorMessageSent()));
		LOG_INFO(QString("[MessageCorrect] chat window hooked, contact=%1, connections=%2%3%4").arg(AWindow->contactJid().full()).arg(keyConnected).arg(menuConnected).arg(sentConnected));
	}
}

void MessageCorrect::onEditorKeyEvent(QKeyEvent *AKeyEvent, bool &AHook)
{
	IMessageEditWidget *editor = qobject_cast<IMessageEditWidget *>(sender());
	IMessageChatWindow *window = findEditWindow(sender());
	if (editor==NULL || window==NULL || !isEnabled())
		return;

	const QString key = chatKey(window->streamJid(),window->contactJid());

	if (AKeyEvent->key()==Qt::Key_Escape && FEditSessions.contains(key))
	{
		AHook = true;
		cancelMessageEditing(editor,key);
	}
	else if (AKeyEvent->key()==Qt::Key_Up && AKeyEvent->modifiers()==Qt::NoModifier
		&& !FOutgoingRecords.value(key).isEmpty())
	{
		// An empty editor with Up loads the latest sent message. Further Up
		// presses change nothing: only the last message is correctable.
		QTextDocument *document = editor->document();
		if (document!=NULL && (FEditSessions.contains(key) || document->toPlainText().isEmpty()))
		{
			AHook = true;
			if (!FEditSessions.contains(key))
				startMessageEditing(editor,key);
		}
	}
	else if (AKeyEvent->key()==Qt::Key_Down && AKeyEvent->modifiers()==Qt::NoModifier
		&& FEditSessions.contains(key))
	{
		// Down leaves the correcting state and returns the empty editor.
		AHook = true;
		cancelMessageEditing(editor,key);
	}
}

void MessageCorrect::onEditorContextMenuRequested(const QPoint &APosition, Menu *AMenu)
{
	Q_UNUSED(APosition);

	IMessageEditWidget *editor = qobject_cast<IMessageEditWidget *>(sender());
	IMessageChatWindow *window = findEditWindow(sender());
	if (editor==NULL || window==NULL || AMenu==NULL || !isEnabled())
		return;

	const QString key = chatKey(window->streamJid(),window->contactJid());
	QTextDocument *document = editor->document();
	if (FOutgoingRecords.contains(key) && document!=NULL && document->toPlainText().isEmpty())
	{
		Action *action = new Action(AMenu);
		action->setText(tr("Edit last message"));
		action->setData(0,key);
		connect(action,SIGNAL(triggered(bool)),SLOT(onEditMessageActionTriggered()));
		AMenu->addAction(action);
	}
}

void MessageCorrect::onEditorMessageSent()
{
	// The editor message buffer state is not relevant after sending: hide
	// the editing hint even when the send consumed another session.
	IMessageEditWidget *editor = qobject_cast<IMessageEditWidget *>(sender());
	if (editor!=NULL && editor->textEdit()!=NULL)
	{
		editor->textEdit()->setPlaceholderText(QString());
		setEditorCorrectionMode(editor,false);
	}
}

void MessageCorrect::onEditMessageActionTriggered()
{
	Action *action = qobject_cast<Action *>(sender());
	if (action == NULL)
		return;

	const QString key = action->data(0).toString();
	foreach(IMessageChatWindow *window, FMessageWidgets!=NULL ? FMessageWidgets->chatWindows() : QList<IMessageChatWindow *>())
	{
		if (window->editWidget()!=NULL && chatKey(window->streamJid(),window->contactJid())==key)
		{
			startMessageEditing(window->editWidget(),key);
			return;
		}
	}
}
