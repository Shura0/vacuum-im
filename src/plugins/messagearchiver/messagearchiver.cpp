#include <QActionGroup>
#include <QComboBox>
#include <QSpinBox>
#include <utils/qtcompat.h>
#include "messagearchiver.h"

#include <algorithm>
#include <QDir>
#include <QFile>
#include <definitions/resources.h>
#include <definitions/menuicons.h>
#include <definitions/messagestoredefs.h>
#include <definitions/shortcuts.h>
#include <definitions/namespaces.h>
#include <definitions/actiongroups.h>
#include <definitions/toolbargroups.h>
#include <definitions/internalerrors.h>
#include <definitions/optionvalues.h>
#include <definitions/optionnodes.h>
#include <definitions/optionnodeorders.h>
#include <definitions/optionwidgetorders.h>
#include <definitions/messagedataroles.h>
#include <definitions/messagesources.h>
#include <definitions/rosterindexkinds.h>
#include <definitions/rosterindexroles.h>
#include <definitions/stanzahandlerorders.h>
#include <definitions/sessionnegotiatororders.h>
#include <definitions/shortcutgrouporders.h>
#include <definitions/statisticsparams.h>
#include <definitions/recentitemtypes.h>
#include <interfaces/ifilemessagearchive.h>
#include <utils/widgetmanager.h>
#include <utils/xmpperror.h>
#include <utils/shortcuts.h>
#include <utils/options.h>
#include <utils/logger.h>

#define ARCHIVE_DIR_NAME           "archive"
#define PENDING_FILE_NAME          "pending.xml"
// Seconds of overlap between the newest server archive message and a forward
// catch-up pass. Messages at the boundary may be downloaded twice, but the
// local archive drops the copies by their stanza id, so a clock skew can not
// swallow a message.
#define ARCHIVE_SYNC_OVERLAP       120
// Number of messages downloaded in one server archive pass. A shorter pass
// means the beginning of the archive was reached.
#define ARCHIVE_SYNC_BATCH         10000
// The MAM engine may drop the repeated boundary results of two pages before
// the archiver sees them, so a pass that hit the batch limit can arrive a few
// messages short of it.
#define ARCHIVE_SYNC_SLACK         100
// Safety limit of passes per connect: the full archive is downloaded right
// after connecting, but a broken server must not keep the client busy forever.
#define ARCHIVE_SYNC_MAX_PASSES    100
// Account option that keeps the server archive synchronization markers: the
// newest and the oldest synchronized message, and whether the beginning of the
// archive was reached.
#define ARCHIVE_SYNC_OPTION        "history-sync"
// Format version of the stored markers. Values without it were written by a
// build that synchronized per contact, so they are ignored and the next
// synchronization is a full archive-wide one.
#define ARCHIVE_SYNC_VERSION       "v3"

#define SHC_MESSAGE_BODY           "/message/body"

#define ADR_STREAM_JID             Action::DR_StreamJid
#define ADR_CONTACT_JID            Action::DR_Parametr1
#define ADR_FILTER_START           Action::DR_Parametr2
#define ADR_FILTER_END             Action::DR_Parametr3
#define ADR_GROUP_KIND             Action::DR_Parametr4

MessageArchiver::MessageArchiver()
{
	FPluginManager = NULL;
	FXmppStreamManager = NULL;
	FStanzaProcessor = NULL;
	FOptionsManager = NULL;
	FAccountManager = NULL;
	FDataForms = NULL;
	FRostersViewPlugin = NULL;
	FMessageWidgets = NULL;
	FMultiChatManager = NULL;
	FEndToEndEncryption = NULL;
	FRecentContacts = NULL;
}

MessageArchiver::~MessageArchiver()
{

}

void MessageArchiver::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("History");
	APluginInfo->description = tr("Allows to save the history of communications");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Potapov S.A. aka Lion";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(XMPPSTREAMS_UUID));
	APluginInfo->dependences.append(QUuid(STANZAPROCESSOR_UUID));
}

bool MessageArchiver::initConnections(IPluginManager *APluginManager, int &AInitOrder)
{
	Q_UNUSED(AInitOrder);
	FPluginManager = APluginManager;

	IPlugin *plugin = APluginManager->pluginInterface("IXmppStreamManager").value(0,NULL);
	if (plugin)
	{
		FXmppStreamManager = qobject_cast<IXmppStreamManager *>(plugin->instance());
		if (FXmppStreamManager)
		{
			connect(FXmppStreamManager->instance(),SIGNAL(streamOpened(IXmppStream *)),SLOT(onXmppStreamOpened(IXmppStream *)));
			connect(FXmppStreamManager->instance(),SIGNAL(streamClosed(IXmppStream *)),SLOT(onXmppStreamClosed(IXmppStream *)));
		}
	}

	plugin = APluginManager->pluginInterface("IStanzaProcessor").value(0,NULL);
	if (plugin)
	{
		FStanzaProcessor = qobject_cast<IStanzaProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IOptionsManager").value(0,NULL);
	if (plugin)
	{
		FOptionsManager = qobject_cast<IOptionsManager *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IAccountManager").value(0,NULL);
	if (plugin)
	{
		FAccountManager = qobject_cast<IAccountManager *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IRostersViewPlugin").value(0,NULL);
	if (plugin)
	{
		FRostersViewPlugin = qobject_cast<IRostersViewPlugin *>(plugin->instance());
		if (FRostersViewPlugin)
		{
			connect(FRostersViewPlugin->rostersView()->instance(),SIGNAL(indexMultiSelection(const QList<IRosterIndex *> &, bool &)),
				SLOT(onRostersViewIndexMultiSelection(const QList<IRosterIndex *> &, bool &)));
			connect(FRostersViewPlugin->rostersView()->instance(),SIGNAL(indexContextMenu(const QList<IRosterIndex *> &, quint32, Menu *)),
				SLOT(onRostersViewIndexContextMenu(const QList<IRosterIndex *> &, quint32, Menu *)));
		}
	}

	plugin = APluginManager->pluginInterface("IDataForms").value(0,NULL);
	if (plugin)
	{
		FDataForms = qobject_cast<IDataForms *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IMessageWidgets").value(0,NULL);
	if (plugin)
	{
		FMessageWidgets = qobject_cast<IMessageWidgets *>(plugin->instance());
		if (FMessageWidgets)
		{
			connect(FMessageWidgets->instance(),SIGNAL(toolBarWidgetCreated(IMessageToolBarWidget *)),SLOT(onToolBarWidgetCreated(IMessageToolBarWidget *)));
		}
	}

	plugin = APluginManager->pluginInterface("IMultiUserChatManager").value(0,NULL);
	if (plugin)
	{
		FMultiChatManager = qobject_cast<IMultiUserChatManager *>(plugin->instance());
		if (FMultiChatManager)
		{
			connect(FMultiChatManager->instance(),SIGNAL(multiUserContextMenu(IMultiUserChatWindow *, IMultiUser *, Menu *)),
				SLOT(onMultiUserContextMenu(IMultiUserChatWindow *, IMultiUser *, Menu *)));
		}
	}

	plugin = APluginManager->pluginInterface("IRecentContacts").value(0,NULL);
	if (plugin)
		FRecentContacts = qobject_cast<IRecentContacts *>(plugin->instance());

	connect(this,SIGNAL(requestFailed(const QString &, const XmppError &)),
		SLOT(onSelfRequestFailed(const QString &, const XmppError &)));
	connect(this,SIGNAL(headersLoaded(const QString &, const QList<IArchiveHeader> &)),
		SLOT(onSelfHeadersLoaded(const QString &, const QList<IArchiveHeader> &)));
	connect(this,SIGNAL(collectionLoaded(const QString &, const IArchiveCollection &)),
		SLOT(onSelfCollectionLoaded(const QString &, const IArchiveCollection &)));

	IPlugin *e2ePlugin = APluginManager->pluginInterface("IEndToEndEncryption").value(0,NULL);
	if (e2ePlugin)
	{
		FEndToEndEncryption = qobject_cast<IEndToEndEncryption *>(e2ePlugin->instance());
		if (FEndToEndEncryption)
			connect(FEndToEndEncryption->instance(),SIGNAL(destroyed(QObject *)),
				SLOT(onEndToEndEncryptionDestroyed(QObject *)));
	}

	connect(Options::instance(),SIGNAL(optionsChanged(const OptionsNode &)),SLOT(onOptionsChanged(const OptionsNode &)));
	connect(Shortcuts::instance(),SIGNAL(shortcutActivated(const QString &, QWidget *)),SLOT(onShortcutActivated(const QString &, QWidget *)));

	return FXmppStreamManager!=NULL && FStanzaProcessor!=NULL;
}

bool MessageArchiver::initObjects()
{
	Shortcuts::declareShortcut(SCT_MESSAGEWINDOWS_SHOWHISTORY, tr("Show history"), tr("Ctrl+H","Show history"));
	Shortcuts::declareShortcut(SCT_ROSTERVIEW_SHOWHISTORY,tr("Show history"),tr("Ctrl+H","Show history"),Shortcuts::WidgetShortcut);

	XmppError::registerError(NS_INTERNAL_ERROR,IERR_HISTORY_HEADERS_LOAD_ERROR,tr("Failed to load conversation headers"));
	XmppError::registerError(NS_INTERNAL_ERROR,IERR_HISTORY_CONVERSATION_SAVE_ERROR,tr("Failed to save conversation"));
	XmppError::registerError(NS_INTERNAL_ERROR,IERR_HISTORY_CONVERSATION_LOAD_ERROR,tr("Failed to load conversation"));
	XmppError::registerError(NS_INTERNAL_ERROR,IERR_HISTORY_CONVERSATION_REMOVE_ERROR,tr("Failed to remove conversation"));

	if (FRostersViewPlugin)
	{
		Shortcuts::insertWidgetShortcut(SCT_ROSTERVIEW_SHOWHISTORY,FRostersViewPlugin->rostersView()->instance());
	}
	if (FOptionsManager)
	{
		IOptionsDialogNode historyNode = { ONO_HISTORY, OPN_HISTORY, MNI_HISTORY, tr("History") };
		FOptionsManager->insertOptionsDialogNode(historyNode);
		FOptionsManager->insertOptionsDialogHolder(this);
	}
	return true;
}

bool MessageArchiver::initSettings()
{
	Options::setDefaultValue(OPV_HISTORY_ENGINE_ENABLED,true);
	// The two local engines are controlled by a single pair of settings in
	// the History page, not by the per-engine checkboxes below.
	Options::setDefaultValue(OPV_HISTORY_LOCALSTORE,true);
	Options::setDefaultValue(OPV_HISTORY_LOCALFORMAT,"sql");
	Options::setDefaultValue(OPV_HISTORY_RETENTION_DAYS,0);   // 0 = keep everything
	Options::setDefaultValue(OPV_HISTORY_ARCHIVEVIEW_FONTPOINTSIZE,10);

	return true;
}

bool MessageArchiver::stanzaReadWrite(int AHandlerId, const Jid &AStreamJid, Stanza &AStanza, bool &AAccept)
{
	if (FSHIMessageIn.value(AStreamJid) == AHandlerId)
	{
		Message message(AStanza);
		processMessage(AStreamJid,message,true);
	}
	else if (FSHIMessageOut.value(AStreamJid) == AHandlerId)
	{
		Message message(AStanza);
		processMessage(AStreamJid,message,false);
	}
	return false;
}

QMultiMap<int, IOptionsDialogWidget *> MessageArchiver::optionsDialogWidgets(const QString &ANodeId, QWidget *AParent)
{
	QMultiMap<int, IOptionsDialogWidget *>  widgets;
	QStringList nodeTree = ANodeId.split(".",Qt::SkipEmptyParts);
	if (ANodeId == OPN_HISTORY)
	{
		// The local backend is exclusive, so the user gets one switch and one
		// format selector instead of two confusing per-engine checkboxes.
		widgets.insert(OWO_HISTORY_LOCALSTORE,FOptionsManager->newOptionsDialogWidget(
			Options::node(OPV_HISTORY_LOCALSTORE),tr("Local store"),AParent));
		QComboBox *formatCombo = new QComboBox(AParent);
		formatCombo->addItem(tr("SQL"),"sql");
		formatCombo->addItem(tr("XML"),"xml");
		widgets.insert(OWO_HISTORY_LOCALFORMAT,FOptionsManager->newOptionsDialogWidget(
			Options::node(OPV_HISTORY_LOCALFORMAT),tr("Local store format:"),formatCombo,AParent));

		// The XML backend keeps its own advanced settings (location, database
		// sync and collection sizes). Show them only while XML is selected so
		// the two formats do not present a confusing pile of options at once.
		IArchiveEngine *fileEngine = findArchiveEngine(QUuid(FILEMESSAGEARCHIVE_UUID));
		IOptionsDialogWidget *xmlSettings = fileEngine!=NULL ? fileEngine->engineSettingsWidget(AParent) : NULL;
		if (xmlSettings!=NULL)
		{
			QWidget *xmlWidget = xmlSettings->instance();
			xmlWidget->setVisible(Options::node(OPV_HISTORY_LOCALFORMAT).value().toString()=="xml");
			connect(formatCombo,&QComboBox::currentIndexChanged,AParent,[formatCombo,xmlWidget](int) {
				xmlWidget->setVisible(formatCombo->currentData().toString()=="xml");
			});
			widgets.insert(OWO_HISTORY_XMLSETTINGS,xmlSettings);
		}

		// The local SQL store can drop rows older than this many days. Zero
		// keeps the whole history; the cleanup runs at startup and whenever the
		// setting changes, so disabling it never removes anything.
		QSpinBox *retentionSpin = new QSpinBox(AParent);
		retentionSpin->setRange(0,3650);
		retentionSpin->setSuffix(tr(" days (0 - keep all)"));
		widgets.insert(OWO_HISTORY_RETENTION,FOptionsManager->newOptionsDialogWidget(
			Options::node(OPV_HISTORY_RETENTION_DAYS),tr("Keep local history for:"),retentionSpin,AParent));

		int index = 0;
		widgets.insert(OHO_HISORY_ENGINES, FOptionsManager->newOptionsDialogHeader(tr("Used history archives"),AParent));
		foreach(IArchiveEngine *engine, archiveEngines())
		{
			// The local engines are selected by the format above; only the
			// remote/server engines keep their own checkbox here.
			if (engine->engineId()==QUuid(SQLMESSAGESTORE_UUID) || engine->engineId()==QUuid(FILEMESSAGEARCHIVE_UUID))
				continue;
			OptionsNode node = Options::node(OPV_HISTORY_ENGINE_ITEM,engine->engineId().toString()).node("enabled");
			widgets.insert(OWO_HISORY_ENGINE,FOptionsManager->newOptionsDialogWidget(node,engine->engineName(),AParent));

			IOptionsDialogWidget *engineSettings = engine->engineSettingsWidget(AParent);
			if (engineSettings)
			{
				widgets.insert(OHO_HISTORY_ENGINNAME + index,FOptionsManager->newOptionsDialogHeader(engine->engineName(),AParent));
				widgets.insert(OWO_HISTORY_ENGINESETTINGS + index,engineSettings);
				index += 10;
			}
		}
	}
	return widgets;
}


bool MessageArchiver::isReady(const Jid &AStreamJid) const
{
	return FArchivePrefs.contains(AStreamJid);
}

QString MessageArchiver::archiveDirPath(const Jid &AStreamJid) const
{
	if (FArchiveDirPath.isEmpty())
	{
		QDir dir(FPluginManager->homePath());
		dir.mkdir(ARCHIVE_DIR_NAME);
		FArchiveDirPath = dir.cd(ARCHIVE_DIR_NAME) ? dir.absolutePath() : QString();
	}
	if (AStreamJid.isValid() && !FArchiveDirPath.isEmpty())
	{
		QString streamDir = Jid::encode(AStreamJid.pBare());

		QDir dir(FArchiveDirPath);
		dir.mkdir(streamDir);
		return dir.cd(streamDir) ? dir.absolutePath() : QString();
	}
	return FArchiveDirPath;
}

QWidget *MessageArchiver::showArchiveWindow(const QMultiMap<Jid,Jid> &AAddresses)
{
	ArchiveViewWindow *window = new ArchiveViewWindow(this,AAddresses);
	WidgetManager::showActivateRaiseWindow(window);
	return window;
}

bool MessageArchiver::isArchivingAllowed(const Jid &AStreamJid, const Jid &AItemJid, const QString &AThreadId) const
{
	if (isReady(AStreamJid) && AItemJid.isValid())
	{
		IArchiveItemPrefs itemPrefs = archiveItemPrefs(AStreamJid, AItemJid, AThreadId);
		return itemPrefs.save != ARCHIVE_SAVE_FALSE;
	}
	return false;
}

IArchiveStreamPrefs MessageArchiver::archivePrefs(const Jid &AStreamJid) const
{
	return FArchivePrefs.value(AStreamJid);
}

IArchiveItemPrefs MessageArchiver::archiveItemPrefs(const Jid &AStreamJid, const Jid &AItemJid, const QString &AThreadId) const
{
	IArchiveStreamPrefs streamPrefs = archivePrefs(AStreamJid);

	IArchiveItemPrefs sessionPrefs, domainPrefs, barePrefs, fullPrefs;
	if (!AThreadId.isEmpty() && streamPrefs.sessionPrefs.contains(AThreadId))
	{
		IArchiveSessionPrefs sprefs = streamPrefs.sessionPrefs.value(AThreadId);
		sessionPrefs = archiveItemPrefs(AStreamJid,AItemJid);
		sessionPrefs.otr = sprefs.otr;
		sessionPrefs.save = sprefs.save;
	}
	else for (QMap<Jid, IArchiveItemPrefs>::const_iterator it = streamPrefs.itemPrefs.constBegin(); it != streamPrefs.itemPrefs.constEnd(); ++it)
	{
		QString node = it.key().pNode();
		QString domain = it.key().pDomain();
		QString resource = it.key().pResource();
		if (it->exactmatch)
		{
			if (it.key() == AItemJid)
			{
				fullPrefs = it.value();
				break;
			}
		}
		else if (domain == AItemJid.pDomain())
		{
			if (node == AItemJid.pNode())
			{
				if (resource == AItemJid.pResource())
				{
					fullPrefs = it.value();
					break;
				}
				else if (resource.isEmpty())
				{
					barePrefs = it.value();
				}
			}
			else if (resource.isEmpty() && node.isEmpty())
			{
				domainPrefs = it.value();
			}
		}
	}

	IArchiveItemPrefs itemPrefs;
	if (!sessionPrefs.save.isEmpty())
		itemPrefs = sessionPrefs;
	else if (!fullPrefs.save.isEmpty())
		itemPrefs = fullPrefs;
	else if (!barePrefs.save.isEmpty())
		itemPrefs = barePrefs;
	else if (!domainPrefs.save.isEmpty())
		itemPrefs = domainPrefs;
	else
		itemPrefs = streamPrefs.defaultPrefs;

	return itemPrefs;
}


bool MessageArchiver::submitMessage(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn, int ASource)
{
	// The inbox stores a delivery that has already been displayed elsewhere
	// (a XEP-0280 carbon): do not run the message editors a second time.
	const Jid itemJid = ADirectionIn
		? (!AMessage.from().isEmpty() ? AMessage.from() : AStreamJid.domain())
		: AMessage.to();
	Message message = AMessage;
	message.setData(MDR_MESSAGE_SOURCE,ASource);
	if (!isReady(AStreamJid))
	{
		FPendingMessages[AStreamJid].append(QPair<Message,bool>(message,ADirectionIn));
		return true;
	}
	return saveMessageInternal(AStreamJid,itemJid,message,false,ASource);
}

bool MessageArchiver::saveMessage(const Jid &AStreamJid, const Jid &AItemJid, const Message &AMessage)
{
	return saveMessageInternal(AStreamJid,AItemJid,AMessage,false,MESSAGE_SOURCE_LIVE);
}

bool MessageArchiver::saveMessageInternal(const Jid &AStreamJid, const Jid &AItemJid, const Message &AMessage, bool AForceSave, int ASource)
{
	Q_UNUSED(AForceSave);   // the XEP-0136 server auto-archiving veto is gone, every copy is saved locally
	// Chat states, receipts, markers, reactions and OMEMO key transports have
	// no body (or an empty one) and are not conversation content. The store
	// used to drop them silently in makeRecord; the single inbox must do the
	// same instead of logging a failed save for every mirrored stanza.
	if (AMessage.body().isEmpty() || AMessage.type()==Message::Error)
		return true;
	bool saved = false;
	QString reason;
	const bool archivingAllowed = isArchivingAllowed(AStreamJid,AItemJid,AMessage.threadId());
	IArchiveEngine *engine = archivingAllowed ? findEngineByCapability(AStreamJid,IArchiveEngine::DirectArchiving) : NULL;
	if (engine)
	{
		Message message = AMessage;
		// The storage engine learns where the delivery came from through the
		// message itself: one write path for live stanzas, carbons and replays.
		message.setData(MDR_MESSAGE_SOURCE,ASource);
		bool directionIn = AItemJid==message.from() || AStreamJid==message.to();
		if (prepareMessage(AStreamJid,message,directionIn))
			saved = engine->saveMessage(AStreamJid,message,directionIn);
	}

	if (!saved)
	{
		if (!archivingAllowed)
			reason = QString("Item archiving prefs forbid saving, save=%1").arg(archiveItemPrefs(AStreamJid,AItemJid,AMessage.threadId()).save);
		else if (engine == NULL)
			reason = "Direct archiving engine is not available";
		else if (AMessage.body().isEmpty())
			reason = "Body is empty";
		else if (AMessage.type()!=Message::Chat && AMessage.type()!=Message::GroupChat)
			reason = QString("Message type is not chat, type=%1").arg(AMessage.type());
		else
			reason = "An archive handler or the writer did not accept the message";
		LOG_STRM_WARNING(AStreamJid,QString("Failed to save message into the local archive, with=%1, type=%2, body=%3, id=%4: %5")
			.arg(AItemJid.bare()).arg(AMessage.type()).arg(AMessage.body().length()).arg(AMessage.id(),reason));
	}
	return saved;
}

bool MessageArchiver::saveNote(const Jid &AStreamJid, const Jid &AItemJid, const QString &ANote, const QString &AThreadId)
{
	if (isArchivingAllowed(AStreamJid,AItemJid,AThreadId))
	{
		IArchiveEngine *engine = findEngineByCapability(AStreamJid,IArchiveEngine::DirectArchiving);
		if (engine)
		{
			Message message;
			message.setTo(AStreamJid.full()).setFrom(AItemJid.full()).setBody(ANote).setThreadId(AThreadId);
			return engine->saveNote(AStreamJid,message,true);
		}
	}
	return false;
}

QString MessageArchiver::loadMessages(const Jid &AStreamJid, const IArchiveRequest &ARequest)
{
	QString id = loadHeaders(AStreamJid,ARequest);
	if (!id.isEmpty())
	{
		MessagesRequest request;
		request.request = ARequest;
		request.streamJid = AStreamJid;
		QString localId = QUuid::createUuid().toString();
		FRequestId2LocalId.insert(id,localId);
		FMesssagesRequests.insert(localId,request);
		LOG_STRM_DEBUG(AStreamJid,QString("Load messages request sent, id=%1").arg(localId));
		Logger::startTiming(STMP_HISTORY_MESSAGES_LOAD,localId);
		return localId;
	}
	else
	{
		LOG_STRM_WARNING(AStreamJid,"Failed to send load messages request: Headers not requested");
	}
	return QString();
}

QString MessageArchiver::loadHeaders(const Jid &AStreamJid, const IArchiveRequest &ARequest)
{
	HeadersRequest request;
	QString localId = QUuid::createUuid().toString();
	foreach(IArchiveEngine *engine, engineOrderByCapability(AStreamJid,IArchiveEngine::ArchiveManagement))
	{
		if ((ARequest.engineId.isNull() || ARequest.engineId == engine->engineId()) &&
			(ARequest.text.isEmpty() || engine->isCapable(AStreamJid,IArchiveEngine::FullTextSearch)))
		{
			QString id = engine->loadHeaders(AStreamJid,ARequest);
			if (!id.isEmpty())
			{
				request.engines.append(engine);
				FRequestId2LocalId.insert(id,localId);
			}
			else
			{
				LOG_STRM_WARNING(AStreamJid,QString("Failed to send load headers request to engine=%1").arg(engine->engineName()));
			}
		}
	}

	if (!request.engines.isEmpty())
	{
		request.request = ARequest;
		FHeadersRequests.insert(localId,request);
		LOG_STRM_DEBUG(AStreamJid,QString("Load headers request sent to %1 engines, id=%2").arg(request.engines.count()).arg(localId));
		Logger::startTiming(STMP_HISTORY_HEADERS_LOAD,localId);
		return localId;
	}
	else
	{
		LOG_STRM_WARNING(AStreamJid,"Failed to send load headers request to any engine");
	}

	return QString();
}

QString MessageArchiver::loadCollection(const Jid &AStreamJid, const IArchiveHeader &AHeader)
{
	IArchiveEngine *engine = findArchiveEngine(AHeader.engineId);
	if (engine)
	{
		QString id = engine->loadCollection(AStreamJid,AHeader);
		if (!id.isEmpty())
		{
			CollectionRequest request;
			request.streamJid = AStreamJid;
			request.engine = engine;
			QString localId = QUuid::createUuid().toString();
			FRequestId2LocalId.insert(id,localId);
			FCollectionRequests.insert(localId,request);
			LOG_STRM_DEBUG(AStreamJid,QString("Load collection request sent to engine=%1, id=%2").arg(engine->engineName(),localId));
			return localId;
		}
		else
		{
			LOG_STRM_WARNING(AStreamJid,QString("Failed to send load collection request to engine=%1").arg(engine->engineName()));
		}
	}
	else
	{
		REPORT_ERROR("Failed to send load collection request: Engine not found");
	}
	return QString();
}

QString MessageArchiver::removeCollections(const Jid &AStreamJid, const IArchiveRequest &ARequest)
{
	RemoveRequest request;
	QString localId = QUuid::createUuid().toString();
	foreach(IArchiveEngine *engine, engineOrderByCapability(AStreamJid,IArchiveEngine::ArchiveManagement))
	{
		if (!ARequest.engineId.isNull() && ARequest.engineId != engine->engineId())
			continue;
		QString id = engine->removeCollections(AStreamJid,ARequest);
		if (!id.isEmpty())
		{
			FRequestId2LocalId.insert(id,localId);
			request.engines.append(engine);
		}
		else
		{
			LOG_STRM_WARNING(AStreamJid,QString("Failed to send remove collections request to engine=%1").arg(engine->engineName()));
		}
	}

	if (!request.engines.isEmpty())
	{
		request.request = ARequest;
		FRemoveRequests.insert(localId,request);
		LOG_STRM_DEBUG(AStreamJid,QString("Remove collections request sent to %1 engines, id=%2").arg(request.engines.count()).arg(localId));
		return localId;
	}
	else
	{
		LOG_STRM_WARNING(AStreamJid,"Failed to send remove collections request to any engine");
	}

	return QString();
}

void MessageArchiver::elementToCollection(const Jid &AStreamJid, const QDomElement &AChatElem, IArchiveCollection &ACollection) const
{
	ACollection.header.with = AChatElem.attribute("with");
	ACollection.header.start = DateTime(AChatElem.attribute("start")).toLocal();
	ACollection.header.subject = AChatElem.attribute("subject");
	ACollection.header.threadId = AChatElem.attribute("thread");
	ACollection.header.version = AChatElem.attribute("version").toUInt();

	QDomElement nodeElem = AChatElem.firstChildElement();

	bool isSecsFromStart;
	if (!AChatElem.hasAttribute("secsFromLast"))
	{
		int secsLast = 0;
		isSecsFromStart = true;
		while (!nodeElem.isNull() && isSecsFromStart)
		{
			if (nodeElem.hasAttribute("secs"))
			{
				int secs = nodeElem.attribute("secs").toInt();
				if (secs < secsLast)
					isSecsFromStart = false;
				secsLast = secs;
			}
			nodeElem = nodeElem.nextSiblingElement();
		}
	}
	else
	{
		isSecsFromStart = AChatElem.attribute("secsFromLast")!="true";
	}

	int secsLast = 0;
	QDateTime lastMessageDT;
	nodeElem = AChatElem.firstChildElement();
	while (!nodeElem.isNull())
	{
		if (nodeElem.tagName()=="to" || nodeElem.tagName()=="from")
		{
			Message message;

			Jid with = ACollection.header.with;
			QString nick = nodeElem.attribute("name");
			Jid contactJid(with.node(),with.domain(),nick.isEmpty() ? with.resource() : nick);

			if (nodeElem.tagName()=="to")
			{
				message.setTo(contactJid.full());
				message.setFrom(AStreamJid.full());
				message.setData(MDR_MESSAGE_DIRECTION,IMessageProcessor::DirectionOut);
			}
			else
			{
				message.setTo(AStreamJid.full());
				message.setFrom(contactJid.full());
				message.setData(MDR_MESSAGE_DIRECTION,IMessageProcessor::DirectionIn);
			}

			message.setType(nick.isEmpty() ? Message::Chat : Message::GroupChat);

			QString messageId = nodeElem.attribute("id");
			if (!messageId.isEmpty())
				message.setId(messageId);

			QString utc = nodeElem.attribute("utc");
			if (utc.isEmpty())
			{
				int secs = nodeElem.attribute("secs").toInt();
				QDateTime messageDT = ACollection.header.start.addSecs(isSecsFromStart ? secs : secsLast+secs);

				if (lastMessageDT.isValid() && lastMessageDT>=messageDT)
					messageDT = lastMessageDT.addMSecs(1);

				message.setDateTime(messageDT);
				lastMessageDT = messageDT;
			}
			else
			{
				QDateTime messageDT = DateTime(utc).toLocal();
				message.setDateTime(messageDT.isValid() ? messageDT : ACollection.header.start.addSecs(secsLast));
			}
			secsLast = ACollection.header.start.secsTo(message.dateTime());

			QDomElement childElem = nodeElem.firstChildElement();
			while (!childElem.isNull())
			{
				message.stanza().element().appendChild(childElem.cloneNode(true));
				childElem = childElem.nextSiblingElement();
			}
			message.setThreadId(ACollection.header.threadId);

			ACollection.body.messages.append(message);
		}
		else if (nodeElem.tagName() == "note")
		{
			QString utc = nodeElem.attribute("utc");
			ACollection.body.notes.insert(DateTime(utc).toLocal(),nodeElem.text());
		}
		else if(nodeElem.tagName() == "next")
		{
			ACollection.next.with = nodeElem.attribute("with");
			ACollection.next.start = DateTime(nodeElem.attribute("start")).toLocal();
		}
		else if(nodeElem.tagName() == "previous")
		{
			ACollection.previous.with = nodeElem.attribute("with");
			ACollection.previous.start = DateTime(nodeElem.attribute("start")).toLocal();
		}
		else if (FDataForms && nodeElem.tagName()=="x" && nodeElem.namespaceURI()==NS_JABBER_DATA)
		{
			ACollection.attributes = FDataForms->dataForm(nodeElem);
		}
		nodeElem = nodeElem.nextSiblingElement();
	}
}

void MessageArchiver::collectionToElement(const IArchiveCollection &ACollection, QDomElement &AChatElem, const QString &ASaveMode) const
{
	QDomDocument ownerDoc = AChatElem.ownerDocument();
	AChatElem.setAttribute("with",ACollection.header.with.full());
	AChatElem.setAttribute("start",DateTime(ACollection.header.start).toX85UTC());
	AChatElem.setAttribute("version",ACollection.header.version);
	if (!ACollection.header.subject.isEmpty())
		AChatElem.setAttribute("subject",ACollection.header.subject);
	if (!ACollection.header.threadId.isEmpty())
		AChatElem.setAttribute("thread",ACollection.header.threadId);
	AChatElem.setAttribute("secsFromLast","false");

	bool groupChat = false;
	QList<Message>::const_iterator messageIt = ACollection.body.messages.constBegin();
	QMultiMap<QDateTime,QString>::const_iterator noteIt = ACollection.body.notes.constBegin();
	while(messageIt!=ACollection.body.messages.constEnd() || noteIt!=ACollection.body.notes.constEnd())
	{
		bool writeNote = false;
		bool writeMessage = false;
		if (noteIt == ACollection.body.notes.constEnd())
			writeMessage = true;
		else if (messageIt == ACollection.body.messages.constEnd())
			writeNote = true;
		else if (messageIt->dateTime() <= noteIt.key())
			writeMessage = true;
		else
			writeNote = true;

		if (writeMessage)
		{
			groupChat |= messageIt->type()==Message::GroupChat;
			if (!groupChat || messageIt->fromJid().hasResource())
			{
				bool directionIn = ACollection.header.with.pBare() == messageIt->fromJid().pBare();
				QDomElement messageElem = AChatElem.appendChild(ownerDoc.createElement(directionIn ? "from" : "to")).toElement();

				int secs = ACollection.header.start.secsTo(messageIt->dateTime());
				if (secs >= 0)
					messageElem.setAttribute("secs",secs);
				else
					messageElem.setAttribute("utc",DateTime(messageIt->dateTime()).toX85UTC());

				if (groupChat)
					messageElem.setAttribute("name",messageIt->fromJid().resource());

				if (!messageIt->id().isEmpty())
					messageElem.setAttribute("id",messageIt->id());

				if (ASaveMode==ARCHIVE_SAVE_MESSAGE || ASaveMode==ARCHIVE_SAVE_STREAM)
				{
					QDomElement childElem = messageIt->stanza().element().firstChildElement();
					while (!childElem.isNull())
					{
						if (childElem.tagName() != "thread")
							messageElem.appendChild(childElem.cloneNode(true));
						childElem = childElem.nextSiblingElement();
					}
				}
				else if (ASaveMode == ARCHIVE_SAVE_BODY)
				{
					messageElem.appendChild(ownerDoc.createElement("body")).appendChild(ownerDoc.createTextNode(messageIt->body()));
				}
			}
			++messageIt;
		}

		if (writeNote)
		{
			QDomElement noteElem = AChatElem.appendChild(ownerDoc.createElement("note")).toElement();
			noteElem.setAttribute("utc",DateTime(noteIt.key()).toX85UTC());
			noteElem.appendChild(ownerDoc.createTextNode(noteIt.value()));
			++noteIt;
		}
	}

	if (ACollection.previous.with.isValid() && ACollection.previous.start.isValid())
	{
		QDomElement prevElem = AChatElem.appendChild(ownerDoc.createElement("previous")).toElement();
		prevElem.setAttribute("with",ACollection.previous.with.full());
		prevElem.setAttribute("start",DateTime(ACollection.previous.start).toX85UTC());
	}

	if (ACollection.next.with.isValid() && ACollection.next.start.isValid())
	{
		QDomElement nextElem = AChatElem.appendChild(ownerDoc.createElement("next")).toElement();
		nextElem.setAttribute("with",ACollection.next.with.full());
		nextElem.setAttribute("start",DateTime(ACollection.next.start).toX85UTC());
	}

	if (FDataForms && FDataForms->isFormValid(ACollection.attributes))
	{
		FDataForms->xmlForm(ACollection.attributes,AChatElem);
	}
}

void MessageArchiver::insertArchiveHandler(int AOrder, IArchiveHandler *AHandler)
{
	if (AHandler)
		FArchiveHandlers.insert(AOrder,AHandler);
}

void MessageArchiver::removeArchiveHandler(int AOrder, IArchiveHandler *AHandler)
{
	FArchiveHandlers.remove(AOrder,AHandler);
}

quint32 MessageArchiver::totalCapabilities(const Jid &AStreamJid) const
{
	quint32 caps = 0;
	foreach(IArchiveEngine *engine, FArchiveEngines)
	{
		if (isArchiveEngineEnabled(engine->engineId()))
			caps |= engine->capabilities(AStreamJid);
	}
	return caps;
}

QList<IArchiveEngine *> MessageArchiver::archiveEngines() const
{
	return FArchiveEngines.values();
}

IArchiveEngine *MessageArchiver::findArchiveEngine(const QUuid &AId) const
{
	return FArchiveEngines.value(AId);
}

bool MessageArchiver::isArchiveEngineEnabled(const QUuid &AId) const
{
	// The local backend is chosen by "Local store" + "Local store format"
	// together; the old per-engine checkboxes are no longer shown for them.
	if (AId==QUuid(SQLMESSAGESTORE_UUID) || AId==QUuid(FILEMESSAGEARCHIVE_UUID))
	{
		if (!Options::node(OPV_HISTORY_LOCALSTORE).value().toBool())
			return false;
		const QString format = Options::node(OPV_HISTORY_LOCALFORMAT).value().toString();
		return AId==QUuid(SQLMESSAGESTORE_UUID) ? format=="sql" : format=="xml";
	}
	return Options::node(OPV_HISTORY_ENGINE_ITEM,AId.toString()).value("enabled").toBool();
}

void MessageArchiver::setArchiveEngineEnabled(const QUuid &AId, bool AEnabled)
{
	if (isArchiveEngineEnabled(AId) != AEnabled)
		Options::node(OPV_HISTORY_ENGINE_ITEM,AId.toString()).setValue(AEnabled,"enabled");
}

void MessageArchiver::registerArchiveEngine(IArchiveEngine *AEngine)
{
	if (AEngine!=NULL && !FArchiveEngines.contains(AEngine->engineId()))
	{
		LOG_DEBUG(QString("Archive engine registered, id=%1, name=%2").arg(AEngine->engineId().toString(),AEngine->engineName()));
		connect(AEngine->instance(),SIGNAL(capabilitiesChanged(const Jid &)),
			SLOT(onEngineCapabilitiesChanged(const Jid &)));
		connect(AEngine->instance(),SIGNAL(requestFailed(const QString &, const XmppError &)),
			SLOT(onEngineRequestFailed(const QString &, const XmppError &)));
		connect(AEngine->instance(),SIGNAL(collectionsRemoved(const QString &, const IArchiveRequest &)),
			SLOT(onEngineCollectionsRemoved(const QString &, const IArchiveRequest &)));
		connect(AEngine->instance(),SIGNAL(headersLoaded(const QString &, const QList<IArchiveHeader> &)),
			SLOT(onEngineHeadersLoaded(const QString &, const QList<IArchiveHeader> &)));
		connect(AEngine->instance(),SIGNAL(collectionLoaded(const QString &, const IArchiveCollection &)),
			SLOT(onEngineCollectionLoaded(const QString &, const IArchiveCollection &)));
		FArchiveEngines.insert(AEngine->engineId(),AEngine);
		emit archiveEngineRegistered(AEngine);
		emit totalCapabilitiesChanged(Jid::null);
	}
}

QString MessageArchiver::archiveFilePath(const Jid &AStreamJid, const QString &AFileName) const
{
	if (AStreamJid.isValid() && !AFileName.isEmpty())
	{
		QString dirPath = archiveDirPath(AStreamJid);
		if (!dirPath.isEmpty())
			return dirPath+"/"+AFileName;
	}
	return QString();
}

void MessageArchiver::openArchiveState(const Jid &AStreamJid)
{
	if (!isReady(AStreamJid))
	{
		// The XEP-0136 preferences protocol is gone: the archiver is ready as
		// soon as the stream is, and the stream prefs keep only the defaults
		// that the local file archive resolves per item.
		IArchiveStreamPrefs &prefs = FArchivePrefs[AStreamJid];
		prefs.autoSave = false;
		prefs.autoScope = ARCHIVE_SCOPE_GLOBAL;
		prefs.defaultPrefs.save = ARCHIVE_SAVE_MESSAGE;
		prefs.defaultPrefs.otr = ARCHIVE_OTR_CONCEDE;
		prefs.defaultPrefs.expire = 0;
		prefs.methodAuto = ARCHIVE_METHOD_PREFER;
		prefs.methodLocal = ARCHIVE_METHOD_PREFER;
		prefs.methodManual = ARCHIVE_METHOD_PREFER;

		LOG_STRM_INFO(AStreamJid,"Archive state opened");

		emit archivePrefsOpened(AStreamJid);
		processPendingMessages(AStreamJid);
		// Bring the local file archive up to date right after the stream
		// becomes usable, so opening a chat does not have to wait for the
		// server archive first.
		trySyncServerArchive(AStreamJid);

		emit archivePrefsChanged(AStreamJid);
	}
}

void MessageArchiver::loadPendingMessages(const Jid &AStreamJid)
{
	QFile file(archiveFilePath(AStreamJid,PENDING_FILE_NAME));
	if (file.open(QFile::ReadOnly))
	{
		QString xmlError;
		QDomDocument doc;
		if (setDomContent(doc,&file,true,&xmlError))
		{
			if (AStreamJid.pBare() == doc.documentElement().attribute("jid"))
			{
				QList< QPair<Message,bool> > &messages = FPendingMessages[AStreamJid];
				QDomElement messageElem = doc.documentElement().firstChildElement("message");
				while (!messageElem.isNull())
				{
					bool directionIn = QVariant(messageElem.attribute("x-archive-direction-in")).toBool();
					messageElem.removeAttribute("x-archive-direction-in");
					const QString source = messageElem.attribute("x-archive-message-source");
					messageElem.removeAttribute("x-archive-message-source");

					Stanza stanza(messageElem);
					Message message(stanza);
					// The source role is not in the stanza DOM; without restoring
					// it an early carbon replayed after a restart is stored as
					// a live message and skews correction resolution.
					if (!source.isEmpty())
						message.setData(MDR_MESSAGE_SOURCE,source.toInt());

					if (directionIn)
						message.setTo(AStreamJid.full());
					else
						message.setFrom(AStreamJid.full());
					messages.append(QPair<Message,bool>(message,directionIn));

					messageElem = messageElem.nextSiblingElement("message");
				}
				LOG_STRM_INFO(AStreamJid,QString("Pending messages loaded, count=%1").arg(messages.count()));
			}
			else
			{
				REPORT_ERROR("Failed to load pending messages from file content: Invalid stream JID");
				file.remove();
			}
		}
		else
		{
			REPORT_ERROR(QString("Failed to load pending messages from file content: %1").arg(xmlError));
			file.remove();
		}
	}
	else if (file.exists())
	{
		REPORT_ERROR(QString("Failed to load pending messages from file: %1").arg(file.errorString()));
	}
}

void MessageArchiver::savePendingMessages(const Jid &AStreamJid)
{
	QList< QPair<Message,bool> > messages = FPendingMessages.take(AStreamJid);
	if (!messages.isEmpty())
	{
		QDomDocument doc;
		doc.appendChild(doc.createElement("pending-messages"));
		doc.documentElement().setAttribute("version","1.0");
		doc.documentElement().setAttribute("jid",AStreamJid.pBare());

		for (int i=0; i<messages.count(); i++)
		{
			QPair<Message,bool> &message = messages[i];
			message.first.setDelayed(message.first.dateTime(),message.first.from());
			if (prepareMessage(AStreamJid,message.first,message.second))
			{
				QDomElement messageElem = doc.documentElement().appendChild(doc.importNode(message.first.stanza().element(),true)).toElement();
				messageElem.setAttribute("x-archive-direction-in",QVariant(message.second).toString());
				const QVariant source = message.first.data(MDR_MESSAGE_SOURCE);
				if (source.isValid())
					messageElem.setAttribute("x-archive-message-source",source.toString());
			}
		}

		QFile file(archiveFilePath(AStreamJid,PENDING_FILE_NAME));
		if (file.open(QFile::WriteOnly|QFile::Truncate))
		{
			LOG_STRM_INFO(AStreamJid,QString("Pending messages saved, count=%1").arg(messages.count()));
			file.write(doc.toByteArray());
			file.close();
		}
		else
		{
			REPORT_ERROR(QString("Failed to save pending messages to file: %1").arg(file.errorString()));
		}
	}
}

void MessageArchiver::processPendingMessages(const Jid &AStreamJid)
{
	QList< QPair<Message,bool> > messages = FPendingMessages.take(AStreamJid);
	if (!messages.isEmpty())
	{
		LOG_STRM_INFO(AStreamJid,QString("Processing pending messages, count=%1").arg(messages.count()));
		for (int i = 0; i<messages.count(); i++)
		{
			QPair<Message, bool> message = messages.at(i);
			processMessage(AStreamJid, message.first, message.second);
		}
	}
	QFile::remove(archiveFilePath(AStreamJid,PENDING_FILE_NAME));
}

bool MessageArchiver::prepareMessage(const Jid &AStreamJid, Message &AMessage, bool ADirectionIn)
{
	if (AMessage.body().isEmpty())
		return false;
	if (AMessage.type()==Message::Error)
		return false;
	if (AMessage.type()==Message::GroupChat && !ADirectionIn)
		return false;
	if (AMessage.type()==Message::GroupChat && AMessage.isDelayed())
		return false;

	if (ADirectionIn && AMessage.from().isEmpty())
		AMessage.setFrom(AStreamJid.domain());
	else if (!ADirectionIn && AMessage.to().isEmpty())
		AMessage.setTo(AStreamJid.domain());

	for (QMultiMap<int,IArchiveHandler *>::const_iterator it = FArchiveHandlers.constBegin(); it!=FArchiveHandlers.constEnd(); ++it)
	{
		IArchiveHandler *handler = it.value();
		if (handler->archiveMessageEdit(it.key(),AStreamJid,AMessage,ADirectionIn))
			return false;
	}

	if (AMessage.type()==Message::Chat || AMessage.type()==Message::GroupChat)
	{
		if (!AMessage.threadId().isEmpty())
			AMessage.setThreadId(QString());
	}

	return true;
}

bool MessageArchiver::processMessage(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn, bool AForceSave)
{
	Jid itemJid = ADirectionIn ? (!AMessage.from().isEmpty() ? AMessage.from() : AStreamJid.domain()) : AMessage.to();
	if (!isReady(AStreamJid))
	{
		FPendingMessages[AStreamJid].append(QPair<Message,bool>(AMessage,ADirectionIn));
		return true;
	}
	const int source = AMessage.data(MDR_MESSAGE_SOURCE).isValid()
		? AMessage.data(MDR_MESSAGE_SOURCE).toInt() : MESSAGE_SOURCE_LIVE;
	return saveMessageInternal(AStreamJid,itemJid,AMessage,AForceSave,source);
}

IArchiveEngine *MessageArchiver::findEngineByCapability(const Jid &AStreamJid, quint32 ACapability) const
{
	QMultiMap<int, IArchiveEngine *> order = engineOrderByCapability(AStreamJid,ACapability);
	return !order.isEmpty() ? order.constBegin().value() : NULL;
}

QMultiMap<int, IArchiveEngine *> MessageArchiver::engineOrderByCapability(const Jid &AStreamJid, quint32 ACapability) const
{
	QMultiMap<int, IArchiveEngine *> order;
	for (QMap<QUuid,IArchiveEngine *>::const_iterator it=FArchiveEngines.constBegin(); it!=FArchiveEngines.constEnd(); ++it)
	{
		if (isArchiveEngineEnabled(it.key()))
		{
			int engineOrder = (*it)->capabilityOrder(ACapability,AStreamJid);
			if (engineOrder > 0)
				order.insert(engineOrder,it.value());
		}
	}
	return order;
}

void MessageArchiver::processMessagesRequest(const QString &ALocalId, MessagesRequest &ARequest)
{
	if (!ARequest.lastError.isNull())
	{
		// The archive database is synchronized in the background on startup,
		// so a header can briefly point to a collection file that no longer
		// exists. Skipping that one collection keeps the rest of the history
		// available instead of leaving the whole chat empty.
		LOG_WARNING(QString("Skipping unavailable history collection, id=%1: %2").arg(ALocalId,ARequest.lastError.condition()));
		ARequest.lastError = XmppError();
	}
	if (ARequest.headers.isEmpty() || (quint32)ARequest.body.messages.count()>ARequest.request.maxItems)
	{
		// One canonical ascending order for every source. The cap above already
		// selected the newest collections (headers are loaded newest first), so
		// re-sorting here cannot drop recent messages. The display decides the
		// direction later; a pinned store answer needs no special case.
		std::stable_sort(ARequest.body.messages.begin(),ARequest.body.messages.end(),qLess<Message>());

		REPORT_TIMING(STMP_HISTORY_MESSAGES_LOAD,Logger::finishTiming(STMP_HISTORY_MESSAGES_LOAD,ALocalId));
		LOG_DEBUG(QString("Messages successfully loaded, id=%1").arg(ALocalId));

		emit messagesLoaded(ALocalId,ARequest.body);
		FMesssagesRequests.remove(ALocalId);
	}
	else
	{
		QString id = loadCollection(ARequest.streamJid,ARequest.headers.takeFirst());
		if (!id.isEmpty())
		{
			FRequestId2LocalId.insert(id,ALocalId);
		}
		else
		{
			ARequest.lastError = XmppError(IERR_HISTORY_CONVERSATION_LOAD_ERROR);
			processMessagesRequest(ALocalId,ARequest);
		}
	}
}

void MessageArchiver::processHeadersRequest(const QString &ALocalId, HeadersRequest &ARequest)
{
	if (ARequest.engines.count() == ARequest.headers.count())
	{
		if (!ARequest.engines.isEmpty() || ARequest.lastError.isNull())
		{
			QList<IArchiveHeader> headers;
			foreach(IArchiveEngine *engine, ARequest.engines)
			{
				foreach(const IArchiveHeader &header, ARequest.headers.value(engine))
				{
					if (!headers.contains(header))
						headers.append(header);
				}
			}

			if (ARequest.request.order == Qt::AscendingOrder)
				std::stable_sort(headers.begin(),headers.end(),qLess<IArchiveHeader>());
			else
				std::stable_sort(headers.begin(),headers.end(),qGreater<IArchiveHeader>());

			if ((quint32)headers.count() > ARequest.request.maxItems)
				headers = headers.mid(0,ARequest.request.maxItems);

			REPORT_TIMING(STMP_HISTORY_HEADERS_LOAD,Logger::finishTiming(STMP_HISTORY_HEADERS_LOAD,ALocalId));
			LOG_DEBUG(QString("Headers successfully loaded, id=%1").arg(ALocalId));

			emit headersLoaded(ALocalId,headers);
		}
		else
		{
			Logger::finishTiming(STMP_HISTORY_HEADERS_LOAD,ALocalId);
			LOG_WARNING(QString("Failed to load headers, id=%1: %2").arg(ALocalId,ARequest.lastError.condition()));

			emit requestFailed(ALocalId,ARequest.lastError);
		}
		FHeadersRequests.remove(ALocalId);
	}
}

void MessageArchiver::processCollectionRequest(const QString &ALocalId, CollectionRequest &ARequest)
{
	if (ARequest.lastError.isNull())
	{
		LOG_DEBUG(QString("Collection successfully loaded, id=%1").arg(ALocalId));
		emit collectionLoaded(ALocalId,ARequest.collection);

		// Messages delivered by an archive engine other than the local file
		// archive do not pass through the stanza pipeline, so the normal
		// archiving path is never executed for them (for example, MAM results
		// received while the contact was offline). Save them into the local
		// history here, so it stays complete and decryptable after restart.
		// The store answers are exempt: their rows are already the local
		// history, re-saving them would only feed the store with itself.
		if (ARequest.engine!=NULL && !qobject_cast<IFileMessageArchive *>(ARequest.engine->instance())
			&& ARequest.engine->engineId()!=QUuid(SQLMESSAGESTORE_UUID))
			saveCollectionMessages(ARequest.streamJid,ARequest.collection);
	}
	else
	{
		LOG_WARNING(QString("Failed to load collection, id=%1").arg(ALocalId));
		emit requestFailed(ALocalId,ARequest.lastError);
	}
	FCollectionRequests.remove(ALocalId);
}

void MessageArchiver::saveCollectionMessages(const Jid &AStreamJid, const IArchiveCollection &ACollection, QMap<Jid,QSet<QString> > *AKnownIds, bool AForceSave)
{
	if (ACollection.body.messages.isEmpty() || !ACollection.header.with.isValid())
	{
		LOG_STRM_WARNING(AStreamJid,QString("Fetched history save skipped: %1, with=%2")
			.arg(!ACollection.header.with.isValid() ? "Header contact is not valid" : "Collection is empty")
			.arg(ACollection.header.with.pFull()));
		return;
	}

	// A copy of the same message may already be in the file archive: the live
	// messages are saved on handle, and their storage keeps the stanza id.
	// Skip such messages, because every history load would otherwise add one
	// more copy of the recent messages into the collection files. A background
	// synchronization passes its per-contact cache, so the collection files
	// are scanned once per contact instead of once per collection. The scan
	// key is the bare JID: server archive headers may carry a resource, while
	// the storage keeps all of the contact's collections, including the
	// per-resource ones, under the bare JID directory.
	const Jid withKey = ACollection.header.with.bare();
	QSet<QString> savedIds;
	IArchiveEngine *engine = findEngineByCapability(AStreamJid,IArchiveEngine::DirectArchiving);
	IFileMessageArchive *fileArchive = engine!=NULL ? qobject_cast<IFileMessageArchive *>(engine->instance()) : NULL;
	if (fileArchive)
	{
		QSet<QString> fileIds;
		if (AKnownIds!=NULL && AKnownIds->contains(withKey))
			fileIds = AKnownIds->value(withKey);
		else
			fileIds = fileArchive->loadFileMessageIds(AStreamJid,withKey);
		if (!fileIds.isEmpty())
		{
			foreach(const Message &message, ACollection.body.messages)
			{
				if (!message.id().isEmpty() && fileIds.contains(message.id()))
					savedIds.insert(message.id());
			}
		}
	}

	int savedCount = 0;
	int skipDuplicate = 0;
	int skipDecrypt = 0;
	int skipBody = 0;
	int skipEngine = 0;
	foreach(const Message &message, ACollection.body.messages)
	{
		if (!message.id().isEmpty() && savedIds.contains(message.id()))
		{
			skipDuplicate++;
			continue;
		}

		bool directionIn = message.data(MDR_MESSAGE_DIRECTION).isNull()
			? ACollection.header.with.pBare()==message.fromJid().pBare()
			: message.data(MDR_MESSAGE_DIRECTION).toInt()==IMessageProcessor::DirectionIn;

		// The engine copies keep their wire bodies: the incoming OMEMO
		// messages are encrypted and the outgoing ones carry the unreadable
		// fallback body. Restore the plaintext the same way the history
		// viewers do, and do not store the copies that can not be decrypted.
		Message plain = message;
		// Every archive replay goes through the same inbox as live stanzas
		// and carbons, carrying the origin of the delivery with it.
		plain.setData(MDR_MESSAGE_SOURCE,MESSAGE_SOURCE_ARCHIVE);
		if (FEndToEndEncryption)
			FEndToEndEncryption->decryptMessage(AStreamJid,plain,directionIn);
		if (!plain.stanza().firstElement("encrypted",QStringLiteral("eu.siacs.conversations.axolotl")).isNull()
			|| plain.body().isEmpty())
		{
			if (!plain.stanza().firstElement("encrypted",QStringLiteral("eu.siacs.conversations.axolotl")).isNull())
			{
				LOG_STRM_WARNING(AStreamJid,QString("Failed to decrypt fetched history message, with=%1, id=%2, body=%3")
					.arg(ACollection.header.with.full()).arg(message.id()).arg(plain.body().length()));
				skipDecrypt++;
			}
			else
			{
				skipBody++;
			}
			continue;
		}
		if (processMessage(AStreamJid,plain,directionIn,AForceSave))
		{
			savedIds.insert(message.id());
			savedCount++;
		}
		else
		{
			skipEngine++;
		}
	}

	if (AKnownIds != NULL)
	{
		QSet<QString> &knownIds = (*AKnownIds)[withKey];
		knownIds.unite(savedIds);
	}

	LOG_STRM_INFO(AStreamJid,QString("Fetched history save to local archive finished, with=%1, total=%2, saved=%3, duplicates=%4, decrypt-failed=%5, empty-body=%6, engine-refused=%7")
		.arg(ACollection.header.with.bare()).arg(ACollection.body.messages.count()).arg(savedCount)
		.arg(skipDuplicate).arg(skipDecrypt).arg(skipBody).arg(skipEngine));
}

IArchiveEngine *MessageArchiver::findServerArchiveEngine(const Jid &AStreamJid) const
{
	// The server engines are the archive management engines that are local to
	// this client and not server archives. The file archive owns the local XML
	// collections; the SQL message store is a client-side cache of the same
	// history and must never be picked as a remote archive to synchronize from
	// (its headers are local and have no RSM ids to page through).
	QMultiMap<int, IArchiveEngine *> order = engineOrderByCapability(AStreamJid,IArchiveEngine::ArchiveManagement);
	for (QMultiMap<int, IArchiveEngine *>::const_iterator it=order.constBegin(); it!=order.constEnd(); ++it)
	{
		if (qobject_cast<IFileMessageArchive *>(it.value()->instance()) == NULL
			&& it.value()->engineId() != QUuid(SQLMESSAGESTORE_UUID))
			return it.value();
	}
	return NULL;
}

bool MessageArchiver::loadArchiveSyncState(const Jid &AStreamJid, IArchiveEngine *AEngine, QDateTime &ANewest, QDateTime &AOldest, bool &AEndReached) const
{
	if (AEngine!=NULL && FAccountManager!=NULL)
	{
		IAccount *account = FAccountManager->findAccountByStream(AStreamJid);
		if (account!=NULL)
		{
			QStringList parts = account->optionsNode().value(ARCHIVE_SYNC_OPTION).toString().split('|');
			if (parts.count()==5 && parts.first()==AEngine->engineId().toString()
				&& parts.last()==QString::fromLatin1(ARCHIVE_SYNC_VERSION))
			{
				ANewest = parts.at(1).isEmpty() ? QDateTime() : DateTime(parts.at(1)).toLocal();
				AOldest = parts.at(2).isEmpty() ? QDateTime() : DateTime(parts.at(2)).toLocal();
				AEndReached = (parts.at(3) == "1");
				return true;
			}
		}
	}
	return false;
}

void MessageArchiver::saveArchiveSyncState(const Jid &AStreamJid, IArchiveEngine *AEngine, const ArchiveSyncState &ASync) const
{
	if (AEngine!=NULL && FAccountManager!=NULL)
	{
		IAccount *account = FAccountManager->findAccountByStream(AStreamJid);
		if (account!=NULL)
		{
			QStringList parts;
			parts << AEngine->engineId().toString();
			parts << (ASync.newest.isValid() ? DateTime(ASync.newest).toX85UTC() : QString());
			parts << (ASync.oldest.isValid() ? DateTime(ASync.oldest).toX85UTC() : QString());
			parts << (ASync.endReached ? "1" : "0");
			parts << QString::fromLatin1(ARCHIVE_SYNC_VERSION);
			account->optionsNode().setValue(parts.join('|'),ARCHIVE_SYNC_OPTION);
		}
	}
}

void MessageArchiver::trySyncServerArchive(const Jid &AStreamJid)
{
	if (!isReady(AStreamJid) || FArchiveSyncs.contains(AStreamJid))
		return;

	// Without a local archive the fetched messages would have nowhere to go,
	// and the synchronization markers would then skip them forever.
	if (findEngineByCapability(AStreamJid,IArchiveEngine::DirectArchiving) == NULL)
		return;

	IArchiveEngine *engine = findServerArchiveEngine(AStreamJid);
	if (engine == NULL)
		return;

	// The whole account archive is downloaded, not one contact after another:
	// the local archive is the history source, and it must contain the
	// messages of the people that are not in the roster as well.
	ArchiveSyncState sync;
	sync.engine = engine;
	loadArchiveSyncState(AStreamJid,engine,sync.previousNewest,sync.previousOldest,sync.endReached);
	sync.newest = sync.previousNewest;
	sync.oldest = sync.previousOldest;
	if (sync.previousNewest.isValid())
	{
		sync.phase = ArchiveSyncState::Forward;
	}
	else
	{
		// No newest marker yet: the backward walk starts at the newest message
		// of the server archive and also downloads it.
		sync.phase = ArchiveSyncState::Backfill;
		sync.passEnd = QDateTime();
	}
	FArchiveSyncs.insert(AStreamJid,sync);

	LOG_STRM_INFO(AStreamJid,QString("Server history sync started, engine=%1, newest=%2, oldest=%3, end=%4")
		.arg(engine->engineName())
		.arg(sync.previousNewest.isValid() ? DateTime(sync.previousNewest).toX85UTC() : QString("none"))
		.arg(sync.previousOldest.isValid() ? DateTime(sync.previousOldest).toX85UTC() : QString("none"))
		.arg(sync.endReached ? "reached" : "not-reached"));

	startSyncPass(AStreamJid);
}

void MessageArchiver::startSyncPass(const Jid &AStreamJid)
{
	QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(AStreamJid);
	if (it == FArchiveSyncs.end())
		return;

	IArchiveEngine *engine = it->engine;

	// The server archive is always walked backwards: the newest messages come
	// first and every next page is requested with the rsm item of the oldest
	// message already received. Forward paging is not used at all, because some
	// servers reject the empty <after/> that a first ascending page needs.
	IArchiveRequest request;
	request.order = Qt::DescendingOrder;
	request.maxItems = ARCHIVE_SYNC_BATCH;
	request.end = it->passEnd;
	if (it->phase == ArchiveSyncState::Forward && it->passesCount == 0)
		request.start = it->previousNewest.addSecs(-ARCHIVE_SYNC_OVERLAP);

	it->passesCount++;
	it->messagesCount = 0;
	it->passNewest = QDateTime();
	it->passOldest = QDateTime();
	it->pendingCollections = 0;
	it->headersId.clear();

	QString id = engine->loadHeaders(AStreamJid,request);
	if (id.isEmpty())
	{
		LOG_STRM_WARNING(AStreamJid,QString("Failed to start server history sync pass, engine=%1, end=%2")
			.arg(engine->engineName())
			.arg(request.end.isValid() ? DateTime(request.end).toX85UTC() : QString("none")));
		it->failed = true;
		finishSyncServerArchive(AStreamJid);
		return;
	}

	it->headersId = id;
	FSyncHeaders.insert(id,AStreamJid);
}

void MessageArchiver::processSyncHeaders(const Jid &AStreamJid, const QList<IArchiveHeader> &AHeaders)
{
	{
		QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(AStreamJid);
		if (it == FArchiveSyncs.end())
			return;

		it->pendingCollections += AHeaders.count();
		it->collectionsCount += AHeaders.count();
		IArchiveEngine *engine = it->engine;

		// Every header produced by the server query already carries its
		// messages in the MAM engine cache, so the collections normally load
		// without another round trip.
		foreach(const IArchiveHeader &header, AHeaders)
		{
			QString id = engine->loadCollection(AStreamJid,header);
			if (!id.isEmpty())
			{
				FSyncCollections.insert(id,AStreamJid);
			}
			else
			{
				// The state may already be gone if a synchronous emission
				// completed the whole synchronization.
				QMap<Jid,ArchiveSyncState>::iterator cur = FArchiveSyncs.find(AStreamJid);
				if (cur == FArchiveSyncs.end())
					return;
				cur->failed = true;
				cur->pendingCollections--;
				LOG_STRM_WARNING(AStreamJid,QString("Failed to load server history collection, with=%1, start=%2")
					.arg(header.with.bare()).arg(DateTime(header.start).toX85UTC()));
			}
		}
	}

	QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(AStreamJid);
	if (it!=FArchiveSyncs.end() && it->pendingCollections<=0)
	{
		if (it->failed)
			finishSyncServerArchive(AStreamJid);
		else
			syncPassFinished(AStreamJid);
	}
}

void MessageArchiver::processSyncCollection(const Jid &AStreamJid, const IArchiveCollection &ACollection)
{
	QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(AStreamJid);
	if (it != FArchiveSyncs.end())
	{
		it->messagesCount += ACollection.body.messages.count();
		it->totalMessages += ACollection.body.messages.count();
		QDateTime collectionNewest;
		foreach(const Message &message, ACollection.body.messages)
		{
			if (message.dateTime().isValid())
			{
				if (!it->passNewest.isValid() || message.dateTime()>it->passNewest)
					it->passNewest = message.dateTime();
				if (!it->passOldest.isValid() || message.dateTime()<it->passOldest)
					it->passOldest = message.dateTime();
				if (!collectionNewest.isValid() || message.dateTime()>collectionNewest)
					collectionNewest = message.dateTime();
			}
		}

		// The server archive knows contacts that are not in the roster. Keep
		// their last message time so they can be added to the recent contacts.
		if (collectionNewest.isValid() && ACollection.header.with.isValid())
		{
			QMap<Jid,QDateTime>::iterator recent = it->recentContacts.find(ACollection.header.with);
			if (recent==it->recentContacts.end() || recent.value()<collectionNewest)
				it->recentContacts.insert(ACollection.header.with,collectionNewest);
		}

		saveCollectionMessages(AStreamJid,ACollection,&it->knownIds,true);

		it->pendingCollections--;
		if (it->pendingCollections <= 0)
		{
			if (it->failed)
				finishSyncServerArchive(AStreamJid);
			else
				syncPassFinished(AStreamJid);
		}
	}
}

void MessageArchiver::syncPassFinished(const Jid &AStreamJid)
{
	QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(AStreamJid);
	if (it == FArchiveSyncs.end())
		return;

	// A full batch means the engine stopped at its message limit and there may
	// be more messages behind the oldest one of the pass.
	bool truncated = (it->messagesCount >= ARCHIVE_SYNC_BATCH - ARCHIVE_SYNC_SLACK);
	bool progressed = !it->passEnd.isValid()
		|| (it->passOldest.isValid() && it->passOldest < it->passEnd);

	LOG_STRM_INFO(AStreamJid,QString("Server history sync pass finished, phase=%1, end=%2, collections=%3, messages=%4")
		.arg(it->phase==ArchiveSyncState::Forward ? "forward" : "backfill")
		.arg(it->passEnd.isValid() ? DateTime(it->passEnd).toX85UTC() : QString("none"))
		.arg(it->collectionsCount).arg(it->messagesCount));

	if (it->phase == ArchiveSyncState::Forward)
	{
		if (truncated && it->passOldest.isValid())
		{
			// More messages arrived than one pass can hold, so the newest marker
			// can not be moved yet: the walk first closes the gap down to the
			// newest message of the previous synchronization.
			it->pendingNewest = it->passNewest;
			it->gapStop = it->previousNewest.addSecs(-ARCHIVE_SYNC_OVERLAP);
			it->phase = ArchiveSyncState::Backfill;
			it->passEnd = it->passOldest;
			startSyncPass(AStreamJid);
			return;
		}

		if (it->passNewest.isValid() && (!it->newest.isValid() || it->passNewest>it->newest))
			it->newest = it->passNewest;
		it->pendingNewest = QDateTime();
		saveArchiveSyncState(AStreamJid,it->engine,it.value());

		if (it->endReached)
		{
			finishSyncServerArchive(AStreamJid);
			return;
		}

		it->phase = ArchiveSyncState::Backfill;
		it->passEnd = it->oldest;
		startSyncPass(AStreamJid);
		return;
	}

	// Backfill: the pass walked down to its oldest message.
	if (it->passOldest.isValid() && (!it->oldest.isValid() || it->passOldest<it->oldest))
		it->oldest = it->passOldest;

	// The first pass of a session without a newest marker starts at the newest
	// message of the archive, so it also provides the newest marker.
	if (!it->newest.isValid() && it->passesCount==1 && it->passNewest.isValid())
		it->newest = it->passNewest;

	// A truncated forward pass leaves a gap between its oldest message and the
	// previous synchronization: that gap is filled by the following backfill
	// passes and the newest marker stays untouched until it is closed.
	bool gapFill = it->pendingNewest.isValid();
	bool gapClosed = gapFill && it->passOldest.isValid() && it->passOldest <= it->gapStop;
	if (gapClosed || (gapFill && !truncated))
	{
		if (!it->newest.isValid() || it->pendingNewest>it->newest)
			it->newest = it->pendingNewest;
		it->pendingNewest = QDateTime();
		gapClosed = true;
	}

	if (!truncated)
	{
		// A short batch means the walk reached the beginning of the archive.
		it->endReached = true;
	}
	else if (!gapClosed && !progressed)
	{
		// The server keeps returning the same messages: stop here, but do not
		// claim the archive beginning was reached, so the walk is retried.
		saveArchiveSyncState(AStreamJid,it->engine,it.value());
		finishSyncServerArchive(AStreamJid);
		return;
	}

	bool haveState = it->newest.isValid() || it->oldest.isValid();
	if (haveState)
		saveArchiveSyncState(AStreamJid,it->engine,it.value());

	if (it->endReached)
	{
		finishSyncServerArchive(AStreamJid);
	}
	else if (it->passesCount >= ARCHIVE_SYNC_MAX_PASSES)
	{
		LOG_STRM_INFO(AStreamJid,QString("Server history sync paused after %1 passes, it continues on the next connect").arg(it->passesCount));
		finishSyncServerArchive(AStreamJid);
	}
	else
	{
		it->passEnd = it->oldest;
		startSyncPass(AStreamJid);
	}
}

void MessageArchiver::finishSyncServerArchive(const Jid &AStreamJid, const XmppError &AError)
{
	QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(AStreamJid);
	if (it != FArchiveSyncs.end())
	{
		ArchiveSyncState sync = it.value();
		FArchiveSyncs.erase(it);
		FSyncHeaders.remove(sync.headersId);

		for (QMap<QString,Jid>::iterator colIt=FSyncCollections.begin(); colIt!=FSyncCollections.end(); )
		{
			if (colIt.value() == AStreamJid)
				colIt = FSyncCollections.erase(colIt);
			else
				++colIt;
		}

		// Contacts discovered in the server archive may be absent from the
		// roster, so put them into the recent contacts with the time of their
		// last archived message. The recent contacts plugin keeps the ones
		// that were active later and persists the new ones in private storage.
		if (FRecentContacts!=NULL && FRecentContacts->isReady(AStreamJid) && !sync.recentContacts.isEmpty())
		{
			int updated = 0;
			for (QMap<Jid,QDateTime>::const_iterator recent=sync.recentContacts.constBegin(); recent!=sync.recentContacts.constEnd(); ++recent)
			{
				IRecentItem item;
				item.type = REIT_CONTACT;
				item.streamJid = AStreamJid;
				item.reference = recent.key().pBare();
				if (FRecentContacts->isValidItem(item))
				{
					FRecentContacts->setItemActiveTime(item,recent.value());
					updated++;
				}
			}
			LOG_STRM_INFO(AStreamJid,QString("Server history sync updated %1 recent contacts").arg(updated));
		}

		if (AError.isNull() && !sync.failed)
		{
			LOG_STRM_INFO(AStreamJid,QString("Server history sync finished, engine=%1, collections=%2, messages=%3, passes=%4, newest=%5, oldest=%6, end=%7")
				.arg(sync.engine->engineName()).arg(sync.collectionsCount).arg(sync.totalMessages).arg(sync.passesCount)
				.arg(sync.newest.isValid() ? DateTime(sync.newest).toX85UTC() : QString("none"))
				.arg(sync.oldest.isValid() ? DateTime(sync.oldest).toX85UTC() : QString("none"))
				.arg(sync.endReached ? "reached" : "not-reached"));
		}
		else
		{
			LOG_STRM_WARNING(AStreamJid,QString("Server history sync failed, engine=%1, collections=%2, messages=%3, passes=%4, oldest=%5: %6")
				.arg(sync.engine->engineName()).arg(sync.collectionsCount).arg(sync.totalMessages).arg(sync.passesCount)
				.arg(sync.oldest.isValid() ? DateTime(sync.oldest).toX85UTC() : QString("none"))
				.arg(AError.isNull() ? QString("Request or collection load failed") : AError.condition()));
		}
	}
}

void MessageArchiver::clearSyncServerArchive(const Jid &AStreamJid)
{
	QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(AStreamJid);
	if (it != FArchiveSyncs.end())
	{
		FSyncHeaders.remove(it->headersId);
		FArchiveSyncs.erase(it);
	}

	for (QMap<QString,Jid>::iterator colIt=FSyncCollections.begin(); colIt!=FSyncCollections.end(); )
	{
		if (colIt.value() == AStreamJid)
			colIt = FSyncCollections.erase(colIt);
		else
			++colIt;
	}
}

void MessageArchiver::processRemoveRequest(const QString &ALocalId, RemoveRequest &ARequest)
{
	if (ARequest.engines.isEmpty())
	{
		if (ARequest.lastError.isNull())
		{
			LOG_DEBUG(QString("Collections successfully removed, id=%1").arg(ALocalId));
			emit collectionsRemoved(ALocalId,ARequest.request);
		}
		else
		{
			LOG_WARNING(QString("Failed to remove collections, id=%1: %2").arg(ALocalId,ARequest.lastError.condition()));
			emit requestFailed(ALocalId,ARequest.lastError);
		}
		FRemoveRequests.remove(ALocalId);
	}
}

bool MessageArchiver::isSelectionAccepted(const QList<IRosterIndex *> &ASelected) const
{
	int singleKind = -1;
	foreach(IRosterIndex *index, ASelected)
	{
		Jid contactJid = index->data(RDR_FULL_JID).toString();
		if (!contactJid.isValid())
			return false;
		else if (singleKind!=-1 && singleKind!=index->kind())
			return false;
		singleKind = index->kind();
	}
	return !ASelected.isEmpty();
}

Menu *MessageArchiver::createContextMenu(const QStringList &AStreams, const QStringList &AContacts, QWidget *AParent) const
{
	Q_UNUSED(AContacts);

	// The XEP-0136 preference actions (auto archiving, per-item save modes and
	// off-the-record sessions) are gone with the protocol itself, so the only
	// remaining action is viewing the local history.
	bool isAnyMangement = false;
	foreach(const Jid &streamJid, AStreams)
		isAnyMangement = isAnyMangement || !engineOrderByCapability(streamJid,IArchiveEngine::ArchiveManagement).isEmpty();

	Menu *menu = new Menu(AParent);
	menu->setTitle(tr("History"));
	menu->setIcon(RSR_STORAGE_MENUICONS,MNI_HISTORY);

	if (isAnyMangement)
	{
		Action *viewAction = new Action(menu);
		viewAction->setText(tr("View History"));
		viewAction->setIcon(RSR_STORAGE_MENUICONS,MNI_HISTORY);
		viewAction->setData(ADR_STREAM_JID,AStreams);
		viewAction->setData(ADR_CONTACT_JID,AContacts);
		viewAction->setShortcutId(SCT_ROSTERVIEW_SHOWHISTORY);
		connect(viewAction,SIGNAL(triggered(bool)),SLOT(onShowArchiveWindowByAction(bool)));
		menu->addAction(viewAction,AG_DEFAULT,false);
	}

	return menu;
}

void MessageArchiver::onEngineCapabilitiesChanged(const Jid &AStreamJid)
{
	emit totalCapabilitiesChanged(AStreamJid);
	// The server archive becomes known only after service discovery, which
	// usually finishes after the archive preferences were opened.
	trySyncServerArchive(AStreamJid);
}

void MessageArchiver::onEngineRequestFailed(const QString &AId, const XmppError &AError)
{
	if (FSyncHeaders.contains(AId))
	{
		Jid streamJid = FSyncHeaders.take(AId);
		QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(streamJid);
		if (it == FArchiveSyncs.end())
			return;
		// Some servers answer an archive query with no results with
		// "item-not-found" instead of an empty result set, so a pass without
		// messages is not a synchronization error.
		if (AError.condition() == "item-not-found")
		{
			LOG_STRM_INFO(streamJid,QString("Server history sync: no messages in the requested range, end=%1")
				.arg(it->passEnd.isValid() ? DateTime(it->passEnd).toX85UTC() : QString("none")));
			it->messagesCount = 0;
			it->pendingCollections = 0;
			syncPassFinished(streamJid);
		}
		else
		{
			finishSyncServerArchive(streamJid,AError);
		}
		return;
	}
	else if (FSyncCollections.contains(AId))
	{
		Jid streamJid = FSyncCollections.take(AId);
		QMap<Jid,ArchiveSyncState>::iterator it = FArchiveSyncs.find(streamJid);
		if (it == FArchiveSyncs.end())
			return;
		// The same server quirk applies to a collection request whose range
		// turns out to be empty: skip it and go on with the next one.
		if (AError.condition() == "item-not-found")
		{
			it->pendingCollections--;
			if (it->pendingCollections <= 0)
			{
				if (it->failed)
					finishSyncServerArchive(streamJid);
				else
					syncPassFinished(streamJid);
			}
		}
		else
		{
			finishSyncServerArchive(streamJid,AError);
		}
		return;
	}

	if (FRequestId2LocalId.contains(AId))
	{
		QString localId = FRequestId2LocalId.take(AId);
		IArchiveEngine *engine = qobject_cast<IArchiveEngine *>(sender());
		if (FHeadersRequests.contains(localId))
		{
			HeadersRequest &request = FHeadersRequests[localId];
			request.lastError = AError;
			request.engines.removeAll(engine);
			processHeadersRequest(localId,request);
		}
		else if (FCollectionRequests.contains(localId))
		{
			CollectionRequest &request = FCollectionRequests[localId];
			request.lastError = AError;
			processCollectionRequest(localId,request);
		}
		else if (FRemoveRequests.contains(localId))
		{
			RemoveRequest &request = FRemoveRequests[localId];
			request.lastError = AError;
			request.engines.removeAll(engine);
			processRemoveRequest(localId,request);
		}
	}
}

void MessageArchiver::onEngineHeadersLoaded(const QString &AId, const QList<IArchiveHeader> &AHeaders)
{
	if (FSyncHeaders.contains(AId))
	{
		Jid streamJid = FSyncHeaders.take(AId);
		processSyncHeaders(streamJid,AHeaders);
		return;
	}

	if (FRequestId2LocalId.contains(AId))
	{
		QString localId = FRequestId2LocalId.take(AId);
		if (FHeadersRequests.contains(localId))
		{
			IArchiveEngine *engine = qobject_cast<IArchiveEngine *>(sender());
			HeadersRequest &request = FHeadersRequests[localId];
			request.headers.insert(engine,AHeaders);
			processHeadersRequest(localId,request);
		}
	}
}

void MessageArchiver::onEngineCollectionLoaded(const QString &AId, const IArchiveCollection &ACollection)
{
	if (FSyncCollections.contains(AId))
	{
		Jid streamJid = FSyncCollections.take(AId);
		processSyncCollection(streamJid,ACollection);
		return;
	}

	if (FRequestId2LocalId.contains(AId))
	{
		QString localId = FRequestId2LocalId.take(AId);
		if (FCollectionRequests.contains(localId))
		{
			CollectionRequest &request = FCollectionRequests[localId];
			request.collection = ACollection;
			processCollectionRequest(localId,request);
		}
	}
}

void MessageArchiver::onEngineCollectionsRemoved(const QString &AId, const IArchiveRequest &ARequest)
{
	Q_UNUSED(ARequest);
	if (FRequestId2LocalId.contains(AId))
	{
		QString localId = FRequestId2LocalId.take(AId);
		if (FRemoveRequests.contains(localId))
		{
			IArchiveEngine *engine = qobject_cast<IArchiveEngine *>(sender());
			RemoveRequest &request = FRemoveRequests[localId];
			request.engines.removeAll(engine);
			processRemoveRequest(localId,request);
		}
	}
}

void MessageArchiver::onEndToEndEncryptionDestroyed(QObject *AObject)
{
	Q_UNUSED(AObject);
	// The encryption plugin is gone (usually at shutdown): stop calling into
	// it and never dereference its derived part.
	FEndToEndEncryption = NULL;
}

void MessageArchiver::onSelfRequestFailed(const QString &AId, const XmppError &AError)
{
	if (FRequestId2LocalId.contains(AId))
	{
		QString localId = FRequestId2LocalId.take(AId);
		if (FMesssagesRequests.contains(localId))
		{
			MessagesRequest &request = FMesssagesRequests[localId];
			request.lastError = AError;
			processMessagesRequest(localId,request);
		}
	}
}

void MessageArchiver::onSelfHeadersLoaded(const QString &AId, const QList<IArchiveHeader> &AHeaders)
{
	if (FRequestId2LocalId.contains(AId))
	{
		QString localId = FRequestId2LocalId.take(AId);
		if (FMesssagesRequests.contains(localId))
		{
			MessagesRequest &request = FMesssagesRequests[localId];
			request.headers = AHeaders;
			processMessagesRequest(localId,request);
		}
	}
}

void MessageArchiver::onSelfCollectionLoaded(const QString &AId, const IArchiveCollection &ACollection)
{
	if (FRequestId2LocalId.contains(AId))
	{
		QString localId = FRequestId2LocalId.take(AId);
		if (FMesssagesRequests.contains(localId))
		{
			MessagesRequest &request = FMesssagesRequests[localId];
			request.body.messages += ACollection.body.messages;
			request.body.notes += ACollection.body.notes;
			processMessagesRequest(localId,request);
		}
	}
}

void MessageArchiver::onXmppStreamOpened(IXmppStream *AXmppStream)
{
	if (FStanzaProcessor)
	{
		IStanzaHandle shandle;
		shandle.handler = this;
		shandle.streamJid = AXmppStream->streamJid();

		shandle.order = SHO_DEFAULT;
		shandle.direction = IStanzaHandle::DirectionIn;
		shandle.conditions.append(SHC_MESSAGE_BODY);
		FSHIMessageIn.insert(shandle.streamJid,FStanzaProcessor->insertStanzaHandle(shandle));

		shandle.direction = IStanzaHandle::DirectionOut;
		// The outgoing messages are archived before the end-to-end plugins
		// add their encryption (OMEMO at SHO_MO_OMEMO_ENCRYPT), so the local
		// history is stored decrypted exactly like the incoming one. The
		// stanza itself keeps being encrypted later, this does not affect
		// what goes to the wire or the server archive.
		shandle.order = SHO_MO_ARCHIVER;
		FSHIMessageOut.insert(shandle.streamJid,FStanzaProcessor->insertStanzaHandle(shandle));
	}

	loadPendingMessages(AXmppStream->streamJid());
	openArchiveState(AXmppStream->streamJid());
}

void MessageArchiver::onXmppStreamClosed(IXmppStream *AXmppStream)
{
	if (FStanzaProcessor)
	{
		FStanzaProcessor->removeStanzaHandle(FSHIMessageIn.take(AXmppStream->streamJid()));
		FStanzaProcessor->removeStanzaHandle(FSHIMessageOut.take(AXmppStream->streamJid()));
	}

	savePendingMessages(AXmppStream->streamJid());

	FArchivePrefs.remove(AXmppStream->streamJid());
	clearSyncServerArchive(AXmppStream->streamJid());

	emit archivePrefsChanged(AXmppStream->streamJid());
	emit archivePrefsClosed(AXmppStream->streamJid());
}

void MessageArchiver::onShortcutActivated(const QString &AId, QWidget *AWidget)
{
	if (FRostersViewPlugin && AWidget==FRostersViewPlugin->rostersView()->instance())
	{
		QList<IRosterIndex *> indexes = FRostersViewPlugin->rostersView()->selectedRosterIndexes();
		if (AId==SCT_ROSTERVIEW_SHOWHISTORY && isSelectionAccepted(indexes))
		{
			QMultiMap<Jid,Jid> addresses;
			foreach(IRosterIndex *index, indexes)
			{
				if (index->kind() == RIK_STREAM_ROOT)
				{
					addresses.insert(index->data(RDR_STREAM_JID).toString(),Jid::null);
				}
				else if (index->kind() == RIK_METACONTACT)
				{
					for (int row=0; row<index->childCount(); row++)
					{
						IRosterIndex *metaItemIndex = index->childIndex(row);
						addresses.insert(metaItemIndex->data(RDR_STREAM_JID).toString(),metaItemIndex->data(RDR_PREP_BARE_JID).toString());
					}
				}
				else
				{
					addresses.insert(index->data(RDR_STREAM_JID).toString(),index->data(RDR_PREP_BARE_JID).toString());
				}
			}
			showArchiveWindow(addresses);
		}
	}
}

void MessageArchiver::onRostersViewIndexMultiSelection(const QList<IRosterIndex *> &ASelected, bool &AAccepted)
{
	AAccepted = AAccepted || isSelectionAccepted(ASelected);
}

void MessageArchiver::onRostersViewIndexContextMenu(const QList<IRosterIndex *> &AIndexes, quint32 ALabelId, Menu *AMenu)
{
	if (ALabelId==AdvancedDelegateItem::DisplayId && isSelectionAccepted(AIndexes))
	{
		int indexKind = AIndexes.first()->kind();
		QMap<int, QStringList> rolesMap = FRostersViewPlugin->rostersView()->indexesRolesMap(AIndexes,
			QList<int>()<<RDR_STREAM_JID<<RDR_PREP_BARE_JID<<RDR_ANY_ROLE,RDR_PREP_BARE_JID,RDR_STREAM_JID);

		Menu *menu;
		if (indexKind == RIK_STREAM_ROOT)
			menu = createContextMenu(rolesMap.value(RDR_STREAM_JID),rolesMap.value(RDR_ANY_ROLE),AMenu);
		else
			menu = createContextMenu(rolesMap.value(RDR_STREAM_JID),rolesMap.value(RDR_PREP_BARE_JID),AMenu);

		if (!menu->isEmpty())
			AMenu->addAction(menu->menuAction(),AG_RVCM_ARCHIVER_OPTIONS,true);
		else
			delete menu;
	}
}

void MessageArchiver::onMultiUserContextMenu(IMultiUserChatWindow *AWindow, IMultiUser *AUser, Menu *AMenu)
{
	Menu *menu = createContextMenu(QStringList()<<AWindow->streamJid().pFull(),QStringList()<<AUser->userJid().pFull(),AMenu);
	if (!menu->isEmpty())
		AMenu->addAction(menu->menuAction(),AG_MUCM_ARCHIVER_OPTIONS,true);
	else
		delete menu;
}

void MessageArchiver::onShowArchiveWindowByAction(bool)
{
	Action *action = qobject_cast<Action *>(sender());
	if (action)
	{
		QMultiMap<Jid,Jid> addresses;
		QStringList streams = action->data(ADR_STREAM_JID).toStringList();
		QStringList contacts = action->data(ADR_CONTACT_JID).toStringList();
		for(int i=0; i<streams.count() && i<contacts.count(); i++)
			addresses.insert(streams.at(i),contacts.at(i));
		showArchiveWindow(addresses);
	}
}

void MessageArchiver::onShowArchiveWindowByToolBarAction(bool)
{
	Action *action = qobject_cast<Action *>(sender());
	if (action)
	{
		IMessageToolBarWidget *toolBarWidget = qobject_cast<IMessageToolBarWidget *>(action->parent());
		if (toolBarWidget)
			showArchiveWindow(toolBarWidget->messageWindow()->address()->availAddresses(true));
	}
}

void MessageArchiver::onToolBarWidgetCreated(IMessageToolBarWidget *AWidget)
{
	Action *action = new Action(AWidget->toolBarChanger()->toolBar());
	action->setText(tr("View History"));
	action->setIcon(RSR_STORAGE_MENUICONS,MNI_HISTORY);
	action->setShortcutId(SCT_MESSAGEWINDOWS_SHOWHISTORY);
	connect(action,SIGNAL(triggered(bool)),SLOT(onShowArchiveWindowByToolBarAction(bool)));
	AWidget->toolBarChanger()->insertAction(action,TBG_MWTBW_ARCHIVE_VIEW);
}

void MessageArchiver::onOptionsChanged(const OptionsNode &ANode)
{
	const QString path = ANode.cleanPath();
	if (path == OPV_HISTORY_LOCALSTORE || path == OPV_HISTORY_LOCALFORMAT)
	{
		// Switching the local backend or its format leaves a gap: the messages
		// of the switched period live only in the backend that was active then.
		// Drop the server sync markers of every account so the next connect
		// re-walks the archive into the newly active backend; the row-level and
		// stanza-id dedup keep the re-download cheap for what it already has.
		emit totalCapabilitiesChanged(Jid::null);
		if (FAccountManager!=NULL)
		{
			foreach(IAccount *account, FAccountManager->accounts())
				account->optionsNode().setValue(QString(),ARCHIVE_SYNC_OPTION);
			LOG_INFO("Local history backend changed, the server archive will be re-synchronized on the next connect");
		}
	}
	else if (path == OPV_HISTORY_ENGINE_ENABLED)
	{
		emit archiveEngineEnableChanged(QUuid(ANode.parent().nspace()),ANode.value().toBool());
		emit totalCapabilitiesChanged(Jid::null);
	}
}
