#include "sqlmessagestore.h"
#include "storewriter.h"

#include <QThread>
#include <QDir>
#include <QDomElement>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTimer>
#include <QUuid>
#include <QVariantList>
#include <definitions/archivecapabilityorders.h>
#include <definitions/messagedataroles.h>
#include <definitions/namespaces.h>
#include <definitions/optionvalues.h>
#include <interfaces/imessageprocessor.h>
#include <utils/logger.h>
#include <utils/options.h>

// A store-served history read is answered as a single collection without a
// continuation token, so it is capped. Large enough for any real chat window,
// small enough to keep one read off the UI thread's critical path.
// A history answer is a set of synthetic collections, so it can be paged by
// emitting one collection per chunk instead of cutting the answer off. The
// archiver stops loading collections as soon as the requested maxItems is
// exceeded, so a chat still reads only its tail while the History window can
// walk the whole conversation.
#define STORE_PAGE_SIZE     1000
#define STORE_MAX_READ_ROWS 200000
// Writes are collected and committed in one transaction: a MAM page or a
// reconnect catch-up is dozens of records, and the correction-chain repair
// is then done once per batch instead of once per message.
#define STORE_WRITE_FLUSH_MS    100
#define STORE_WRITE_BATCH_SIZE  100

SqlMessageStore::SqlMessageStore()
{
	FPluginManager = NULL;
	FArchiver = NULL;
	FOptionsManager = NULL;
	FMarksMigrated = false;
	FStore = new StoreDatabase(this);
	connect(FStore,SIGNAL(readyChanged(bool)),SLOT(onStoreReadyChanged(bool)));
	FWriteTimer.setSingleShot(true);
	FWriteTimer.setInterval(STORE_WRITE_FLUSH_MS);
	connect(&FWriteTimer,&QTimer::timeout,this,&SqlMessageStore::flushWrites);
	FWriter = new StoreWriter;
	FWriter->moveToThread(&FWriteThread);
	qRegisterMetaType<IMessageStoreRecord>("IMessageStoreRecord");
	qRegisterMetaType<QList<IMessageStoreRecord>>("QList<IMessageStoreRecord>");
	connect(FWriter,SIGNAL(batchWritten(int,int,const QString &)),SLOT(onBatchWritten(int,int,const QString &)));
	FWriteThread.start();
}

SqlMessageStore::~SqlMessageStore()
{
	flushWrites();
	waitWrites();                 // drain the queue before closing the connection
	QMetaObject::invokeMethod(FWriter,"close",Qt::BlockingQueuedConnection);
	FWriteThread.quit();
	FWriteThread.wait();
	delete FWriter;              // deferred deletion would not run in a stopped thread
	FWriter = NULL;
	FStore->flushRanges();
}

void SqlMessageStore::enqueueWrite(const IMessageStoreRecord &ARecord)
{
	FPendingWrites.append(ARecord);
	if (FPendingWrites.count()>=STORE_WRITE_BATCH_SIZE)
		flushWrites();
	else if (!FWriteTimer.isActive())
		FWriteTimer.start();
}

void SqlMessageStore::flushWrites()
{
	FWriteTimer.stop();
	if (FPendingWrites.isEmpty())
		return;
	const QList<IMessageStoreRecord> batch = FPendingWrites;
	FPendingWrites.clear();
	// Queued: the GUI thread returns immediately, the worker commits in its
	// own SQLite connection. A batch failure is logged in onBatchWritten().
	QMetaObject::invokeMethod(FWriter,"writeBatch",Qt::QueuedConnection,
		Q_ARG(QList<IMessageStoreRecord>,batch));
}

void SqlMessageStore::waitWrites()
{
	flushWrites();               // put any still-queued records on their way
	// Posted after all batches queued so far: FIFO ordering of the worker's
	// event queue makes this a barrier without a separate counter.
	if (FWriteThread.isRunning())
		QMetaObject::invokeMethod(FWriter,"drain",Qt::BlockingQueuedConnection);
}

void SqlMessageStore::onBatchWritten(int AStored, int ATotal, const QString &AError)
{
	if (!AError.isEmpty())
		LOG_ERROR(QString("Failed to store a batch of %1 message rows: %2").arg(ATotal).arg(AError));
	else
		LOG_STRM_INFO(QString(),QString("Stored %1 of %2 message rows in the writer thread")
			.arg(AStored).arg(ATotal));
}

void SqlMessageStore::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("SQL Message Store");
	APluginInfo->description = tr("Stores messages in a local SQLite database as decrypted text, "
		"with per-row deduplication, corrections resolved in the database and MAM coverage ranges");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Vacuum Development Team";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(MESSAGEARCHIVER_UUID));
}

bool SqlMessageStore::initConnections(IPluginManager *APluginManager, int &AInitOrder)
{
	Q_UNUSED(AInitOrder);
	FPluginManager = APluginManager;

	IPlugin *plugin = APluginManager->pluginInterface("IMessageArchiver").value(0,NULL);
	if (plugin)
		FArchiver = qobject_cast<IMessageArchiver *>(plugin->instance());

	plugin = APluginManager->pluginInterface("IOptionsManager").value(0,NULL);
	if (plugin)
		FOptionsManager = qobject_cast<IOptionsManager *>(plugin->instance());
	connect(Options::instance(),SIGNAL(optionsChanged(const OptionsNode &)),SLOT(onOptionChanged(const OptionsNode &)));

	return FArchiver!=NULL;
}

bool SqlMessageStore::initObjects()
{
	// One write path only: the archiver is the single inbox, it selects this
	// engine for direct archiving and hands it every delivery with its source
	// carried in MDR_MESSAGE_SOURCE. No signal hooks and no archive handler.
	FArchiver->registerArchiveEngine(this);
	return true;
}

bool SqlMessageStore::initSettings()
{
	return true;
}

bool SqlMessageStore::startPlugin()
{
	if (!FPluginManager)
		return false;
	const QString dbPath = QDir(FPluginManager->homePath()).filePath("messages.db");
	if (!FStore->open(dbPath))
	{
		LOG_ERROR(QString("Failed to open the message store database: %1").arg(dbPath));
		return false;
	}
	// Apply retention before the writer opens its connection: VACUUM needs an
	// exclusive lock and there is no queued batch to lose at this point.
	FStore->applyRetention(Options::node(OPV_HISTORY_RETENTION_DAYS).value().toInt());
	// The writer owns a second connection to the same WAL database; it must be
	// open before the first queued batch reaches the worker thread.
	QMetaObject::invokeMethod(FWriter,"open",Qt::BlockingQueuedConnection,
		Q_ARG(QString,dbPath));
	return true;
}

QUuid SqlMessageStore::engineId() const
{
	return QUuid(SQLMESSAGESTORE_UUID);
}

QString SqlMessageStore::engineName() const
{
	return tr("Local SQL Store");
}

QString SqlMessageStore::engineDescription() const
{
	return tr("The default local history backend: one SQLite row per message, "
		"kept as decrypted text. Selected by the SQL choice of Local store "
		"format; the file archive is used for the XML choice.");
}

bool SqlMessageStore::storeEnabled() const
{
	// "Local store" + "Local store format" are the single backend switch on
	// the History options page: the store is the default active backend.
	return Options::node(OPV_HISTORY_LOCALSTORE).value().toBool()
		&& Options::node(OPV_HISTORY_LOCALFORMAT).value().toString()=="sql";
}

IOptionsDialogWidget *SqlMessageStore::engineSettingsWidget(QWidget *AParent)
{
	Q_UNUSED(AParent);
	// The settings row is the enabled checkbox itself: while the store is on
	// it is the only local backend, so there is nothing else to configure.
	return NULL;
}

quint32 SqlMessageStore::capabilities(const Jid &AStreamJid) const
{
	Q_UNUSED(AStreamJid);
	if (!FStore->isReady() || !storeEnabled())
		return 0;
	// The store is the default local backend, so it claims the direct
	// archiving too: the archiver routes every local save (live stanza, MAM
	// synchronization, call notes) through it, and the file archive yields
	// its capabilities until the store is switched off on the options page.
	// The FullTextSearch claim is a LIKE-based substring search over the body
	// (a stopgap until the FTS5 table lands), enough for the Conversation
	// History window.
	return IArchiveEngine::DirectArchiving|IArchiveEngine::ArchiveManagement|IArchiveEngine::FullTextSearch;
}

bool SqlMessageStore::isCapable(const Jid &AStreamJid, quint32 ACapability) const
{
	return (capabilities(AStreamJid) & ACapability) == ACapability;
}

int SqlMessageStore::capabilityOrder(quint32 ACapability, const Jid &AStreamJid) const
{
	// engineOrderByCapability queries every registered engine without checking
	// the capability itself, so a not-capable engine must sort itself out.
	if (!isCapable(AStreamJid,ACapability))
		return 0;
	if (ACapability==IArchiveEngine::DirectArchiving)
		return ACO_DIRECT_STORE;
	if (ACapability==IArchiveEngine::ArchiveManagement)
		return ACO_MANAGE_STORE;
	if (ACapability==IArchiveEngine::FullTextSearch)
		return ACO_SEARCH_STORE;
	return 500;
}

bool SqlMessageStore::saveMessage(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn)
{
	if (!FStore->isReady() || !storeEnabled())
		return false;
	// The archiver is the single inbox: it carries the delivery source in the
	// message itself (live stanza, XEP-0280 carbon, server archive replay).
	const QVariant source = AMessage.data(MDR_MESSAGE_SOURCE);
	const int recordSource = source.isValid() ? source.toInt() : (int)IMessageStore::SourceLive;
	IMessageStoreRecord record;
	if (!makeRecord(record, AStreamJid, AMessage, ADirectionIn, recordSource))
		return false;
	// Only an answer of the archive itself proves coverage with its XEP-0313
	// result id; live stanzas and carbons carry no server id. Credit the
	// coverage now: a deduplicated row still proves what the server delivered.
	if (!record.serverId.isEmpty())
		FStore->trackRange(record);
	enqueueWrite(record);
	return true;
}

bool SqlMessageStore::saveNote(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn)
{
	Q_UNUSED(ADirectionIn);  // the archiver builds a note as a line "from" the item
	if (!FStore->isReady() || !storeEnabled())
		return false;
	IMessageStoreRecord record;
	record.streamJid = AStreamJid;
	record.contactJid = Jid(AMessage.fromJid().pBare());
	record.body = AMessage.body();
	record.threadId = AMessage.threadId();
	record.serverTime = QDateTime::currentDateTime();
	record.localTime = record.serverTime;
	record.isNote = true;
	return FStore->insertMessage(record) > 0;
}

QString SqlMessageStore::saveCollection(const Jid &AStreamJid, const IArchiveCollection &ACollection)
{
	Q_UNUSED(AStreamJid); Q_UNUSED(ACollection);
	return QString();
}

QString SqlMessageStore::loadHeaders(const Jid &AStreamJid, const IArchiveRequest &ARequest)
{
	if (!isCapable(AStreamJid,ArchiveManagement))
		return QString();
	if (!ARequest.with.isValid())
		return QString();
	waitWrites();   // the answer must include rows still waiting in the queue

	const QString id = QUuid::createUuid().toString();
	PendingRead pending;
	pending.streamJid = AStreamJid;
	pending.request = ARequest;

	// A header whose collection is never requested (another engine filled the
	// request first) would strand its queued copy; reads are rare, so a
	// generous bounded total with a blunt reset is enough.
	int strandedEntries = 0;
	for (QHash<QString,QList<PendingRead> >::const_iterator it=FPendingReads.constBegin(); it!=FPendingReads.constEnd(); ++it)
		strandedEntries += it.value().count();
	if (strandedEntries > 500)
		FPendingReads.clear();

	const QDateTime to = ARequest.end.isValid() ? ARequest.end : QDateTime::currentDateTime();
	const qint64 wanted = ARequest.maxItems==0xFFFFFFFF
		? STORE_MAX_READ_ROWS
		: qMin<quint64>(ARequest.maxItems,STORE_MAX_READ_ROWS);
	QList<IMessageStoreRecord> records = FStore->loadMessagesRange(AStreamJid,ARequest.with,
		ARequest.start,to,ARequest.order,(int)wanted,ARequest.text);
	if (records.count() >= STORE_MAX_READ_ROWS)
	{
		LOG_STRM_WARNING(AStreamJid,QString("Store history read hit the safety cap of %1 messages, with=%2")
			.arg(STORE_MAX_READ_ROWS).arg(ARequest.with.bare()));
	}
	if (!ARequest.threadId.isEmpty())
	{
		for (QList<IMessageStoreRecord>::iterator it = records.begin(); it != records.end(); )
		{
			if (it->threadId != ARequest.threadId)
				it = records.erase(it);
			else
				++it;
		}
	}
	if (records.isEmpty())
	{
		// Nothing known for this window: answer with no headers, so the other
		// engines serve it. No pending state to clean up.
		QTimer::singleShot(0,this,[this,id]() {
			emit headersLoaded(id,QList<IArchiveHeader>());
		});
		return id;
	}

	// The file archive exposes one collection per conversation session, so the
	// History window shows separate dated nodes instead of one monthly blob.
	// Split the returned rows the same way: a new collection starts on a new
	// calendar day, when the thread changes, or every STORE_PAGE_SIZE rows.
	// The latter is the continuation: the archiver fetches collections until
	// the request's maxItems is satisfied instead of losing the older rows.
	QList<IArchiveHeader> headers;
	QList<PendingRead> groups;
	QString currentDay;
	QString currentThread;
	for (const IMessageStoreRecord &record : records)
	{
		const QString day = record.serverTime.date().toString(Qt::ISODate);
		if (groups.isEmpty() || day!=currentDay || record.threadId!=currentThread
			|| groups.last().collection.body.messages.count()>=STORE_PAGE_SIZE)
		{
			currentDay = day;
			currentThread = record.threadId;
			IArchiveHeader header;
			header.engineId = engineId();
			header.with = ARequest.with;
			header.threadId = record.threadId;
			header.start = record.serverTime;
			PendingRead group;
			group.streamJid = AStreamJid;
			group.request = ARequest;
			group.collection.header = header;
			headers.append(header);
			groups.append(group);
		}
		PendingRead &group = groups.last();
		// Notes ride in the collection body next to the messages: the history
		// rendering shows them as status lines at their recorded time.
		if (record.isNote)
			group.collection.body.notes.insert(record.serverTime,record.body);
		else
			group.collection.body.messages.append(recordToMessage(record));
	}
	// Every request queues its own copy of each day group under the group key:
	// a second window asking for the same conversation concurrently must not
	// overwrite this one's pending entries (see loadCollection).
	for (PendingRead &group : groups)
		FPendingReads[pendingKey(AStreamJid,group.collection.header)].append(group);
	QTimer::singleShot(0,this,[this,id,headers]() {
		emit headersLoaded(id,headers);
	});
	return id;
}

QString SqlMessageStore::loadCollection(const Jid &AStreamJid, const IArchiveHeader &AHeader)
{
	const QString key = pendingKey(AStreamJid,AHeader);
	if (!FPendingReads.contains(key))
		return QString();

	const QString id = QUuid::createUuid().toString();
	QTimer::singleShot(0,this,[this,id,key]() {
		// Dequeue exactly one queued copy: the requests that asked for this
		// group each have their own, so a concurrent window always gets its
		// collectionLoaded() and cannot stall on a taken entry.
		QHash<QString,QList<PendingRead> >::iterator it = FPendingReads.find(key);
		if (it != FPendingReads.end() && !it.value().isEmpty())
		{
			const PendingRead pending = it.value().takeFirst();
			if (it.value().isEmpty())
				FPendingReads.erase(it);
			emit collectionLoaded(id,pending.collection);
		}
	});
	return id;
}

QString SqlMessageStore::removeCollections(const Jid &AStreamJid, const IArchiveRequest &ARequest)
{
	if (!isCapable(AStreamJid,ArchiveManagement) || !ARequest.with.isValid())
		return QString();
	// A real purge this time (the file archive engine keeps its own): the rows
	// of the requested window go away together with the conversation coverage.
	const QString id = QUuid::createUuid().toString();
	const Jid streamJid = AStreamJid;
	const IArchiveRequest request = ARequest;
	QTimer::singleShot(0,this,[this,id,streamJid,request]() {
		waitWrites();   // a purge must also remove rows still in the queue
		if (FStore->removeMessagesRange(streamJid,Jid(request.with.pBare()),request.start,request.end,request.threadId))
			emit collectionsRemoved(id,request);
	});
	return id;
}

QString SqlMessageStore::pendingKey(const Jid &AStreamJid, const IArchiveHeader &AHeader) const
{
	return AStreamJid.bare()+"|"+AHeader.with.bare()+"|"+AHeader.threadId+"|"+AHeader.start.toString(Qt::ISODate);
}

Message SqlMessageStore::recordToMessage(const IMessageStoreRecord &ARecord) const
{
	// Rebuild the fields the history rendering and the cross-engine dedup use:
	// the id (matching the archive/live copy), the direction data role, and the
	// sender/recipient endpoints, so isSameMessage() collapses the copies.
	Message message;
	message.setType(static_cast<Message::MessageType>(ARecord.type));
	Jid contact = ARecord.contactJid;
	if (!ARecord.resource.isEmpty())
		contact.setResource(ARecord.resource);
	if (ARecord.directionIn)
	{
		message.setFrom(contact.full());
		message.setTo(ARecord.streamJid.full());
	}
	else
	{
		message.setFrom(ARecord.streamJid.full());
		message.setTo(contact.full());
	}
	if (!ARecord.stanzaId.isEmpty())
		message.setId(ARecord.stanzaId);
	// The store has already resolved XEP-0308 at the row level: one visible
	// row carries the final text at the original message's timestamp, the
	// replaced rows are hidden. Re-attaching <replace> here would send the
	// style handler looking for a target block that was never rendered; the
	// patch would fall back and the corrected text would appear as a phantom
	// new message in both the chat and the Conversation History window. The
	// file archive and MAM still keep their <replace> children, and live
	// corrections still patch the displayed message in place.
	message.setDateTime(ARecord.serverTime);
	message.setBody(ARecord.body);
	if (!ARecord.subject.isEmpty())
		message.setSubject(ARecord.subject);
	if (!ARecord.threadId.isEmpty())
		message.setThreadId(ARecord.threadId);
	message.setData(MDR_MESSAGE_DIRECTION,ARecord.directionIn ? IMessageProcessor::DirectionIn : IMessageProcessor::DirectionOut);
	// The visible row of a correction chain is the edited version. Mark it so
	// the style can draw the pencil without re-attaching <replace>: that would
	// make messagecorrect look for a target that was never rendered and show a
	// phantom second message.
	if (!ARecord.replacesStanzaId.isEmpty() || !ARecord.replacesServerId.isEmpty())
	{
		message.setData(MDR_MESSAGE_EDITED,true);
		if (!ARecord.replacesStanzaId.isEmpty())
			message.setData(MDR_MESSAGE_REPLACES_ID,ARecord.replacesStanzaId);
	}
	// Several messages can share one second (bridges stamp a whole batch). The
	// row id is the store's arrival order and must win the tie-break, otherwise
	// sorting by the id string silently reverses them.
	if (ARecord.rowId > 0)
		message.setData(MDR_MESSAGE_STORE_ROW_ID,ARecord.rowId);
	// The delivery/display marks are row state, not stanza elements: history
	// renders them from these roles instead of the plugins' old JSON files.
	if (ARecord.receiptState > 0)
		message.setData(MDR_MESSAGE_RECEIPT_STATE,ARecord.receiptState);
	if (ARecord.displayedState > 0)
		message.setData(MDR_MESSAGE_DISPLAYED_STATE,ARecord.displayedState);
	// The OMEMO style handler restores the mark of replayed history from its
	// <omemo status> marker (the file archive keeps it inside the stored
	// stanza), so re-attach it here: without it a restored encrypted message
	// falls back to the "unencrypted" red open lock.
	if (ARecord.encryption == IMessageStore::EncOmemo || ARecord.encryption == IMessageStore::EncOmemoBlocked)
	{
		QDomElement marker = message.stanza().addElement(QStringLiteral("omemo"),QString::fromLatin1(NS_OMEMO_STATUS));
		marker.setAttribute(QStringLiteral("status"),
			ARecord.encryption==IMessageStore::EncOmemoBlocked ? QStringLiteral("blocked") : QStringLiteral("encrypted"));
		if (ARecord.senderDevice != 0)
			marker.setAttribute(QStringLiteral("device"),QString::number(ARecord.senderDevice));
		if (!ARecord.payloadKey.isEmpty())
			marker.setAttribute(QStringLiteral("payload"),ARecord.payloadKey);
	}
	return message;
}

void SqlMessageStore::onOptionChanged(const OptionsNode &ANode)
{
	// The local backend is chosen by the two History settings: toggling
	// either moves the direct archiving and the history reads between this
	// store and the file archive.
	const QString path = ANode.cleanPath();
	if (path==OPV_HISTORY_LOCALSTORE || path==OPV_HISTORY_LOCALFORMAT)
		emit capabilitiesChanged(Jid::null);
	else if (path==OPV_HISTORY_RETENTION_DAYS)
	{
		// The writer connection is live at runtime; VACUUM would fail with
		// SQLITE_BUSY. The startup pruning already compacted the database.
		FStore->applyRetention(ANode.value().toInt(),false);
	}
}

bool SqlMessageStore::isReady() const
{
	// Disabled means not usable for the IMessageStore consumers too: the
	// OMEMO history recovery must not read through a dormant store.
	return FStore->isReady() && storeEnabled();
}

qint64 SqlMessageStore::storeMessage(const IMessageStoreRecord &ARecord, int ASource)
{
	IMessageStoreRecord record = ARecord;
	record.source = ASource;
	return FStore->insertMessage(record);
}

QList<IMessageStoreRecord> SqlMessageStore::loadMessages(const Jid &AStreamJid, const Jid &AContactJid,
	const QDateTime &ABefore, int ACount)
{
	waitWrites();
	return FStore->loadMessages(AStreamJid, AContactJid, ABefore, ACount);
}

bool SqlMessageStore::findMessage(const Jid &AStreamJid, const QString &AId, IMessageStoreRecord &ARecord)
{
	if (!FStore->isReady() || AId.isEmpty())
		return false;
	waitWrites();   // an OMEMO recovery must see a message just queued
	ARecord = FStore->findMessage(AStreamJid, AId);
	return ARecord.rowId > 0 && !ARecord.body.isEmpty();
}

bool SqlMessageStore::findMessage(const Jid &AStreamJid, const Jid &AContactJid,
	const QString &AId, IMessageStoreRecord &ARecord)
{
	if (!FStore->isReady() || AId.isEmpty())
		return false;
	waitWrites();
	ARecord = FStore->findMessage(AStreamJid, AContactJid, AId);
	return ARecord.rowId > 0 && !ARecord.body.isEmpty();
}

bool SqlMessageStore::findMessageByTime(const Jid &AStreamJid, const Jid &AContactJid,
	qint64 AServerSeconds, IMessageStoreRecord &ARecord)
{
	if (!FStore->isReady() || AServerSeconds <= 0)
		return false;
	waitWrites();
	ARecord = FStore->findMessageByTime(AStreamJid, AContactJid, AServerSeconds);
	return ARecord.rowId > 0 && !ARecord.body.isEmpty();
}

bool SqlMessageStore::setMessageReceipt(const Jid &AStreamJid, const Jid &AContactJid,
	const QString &AStanzaId, int AState, const QDateTime &ATime)
{
	if (!FStore->isReady() || AStanzaId.isEmpty())
		return false;
	// The row may still be in the writer queue when a receipt arrives.
	waitWrites();
	return FStore->setMessageReceipt(AStreamJid,AContactJid,AStanzaId,AState,ATime.toSecsSinceEpoch());
}

bool SqlMessageStore::setMessageDisplayed(const Jid &AStreamJid, const Jid &AContactJid,
	const QString &AStanzaId, int AState, const QDateTime &ATime)
{
	if (!FStore->isReady() || AStanzaId.isEmpty())
		return false;
	waitWrites();
	return FStore->setMessageDisplayed(AStreamJid,AContactJid,AStanzaId,AState,ATime.toSecsSinceEpoch());
}

QString SqlMessageStore::pendingMarkerId(const Jid &AStreamJid, const Jid &AWith)
{
	if (!FStore->isReady())
		return QString();
	waitWrites();
	return FStore->pendingMarkerId(AStreamJid,AWith);
}

QString SqlMessageStore::lastDisplayedStanzaId(const Jid &AStreamJid, const Jid &AWith)
{
	if (!FStore->isReady())
		return QString();
	waitWrites();
	return FStore->lastDisplayedStanzaId(AStreamJid,AWith);
}

QList<IMessageStoreRange> SqlMessageStore::loadRanges(const Jid &AStreamJid, const Jid &AWith)
{
	// A reader must also see the windows that are still buffered from the
	// ongoing archive download, otherwise it would re-fetch what is already
	// on its way into the table.
	FStore->flushRanges();
	return FStore->loadRanges(AStreamJid, AWith);
}

bool SqlMessageStore::isCovered(const Jid &AStreamJid, const Jid &AWith,
	const QDateTime &AFrom, const QDateTime &ATo)
{
	waitWrites();   // a just-received row can close the last gap of a window
	FStore->flushRanges();
	return FStore->isCovered(AStreamJid,AWith,AFrom,ATo);
}

QDateTime SqlMessageStore::oldestMessageTime(const Jid &AStreamJid, const Jid &AWith)
{
	waitWrites();
	return FStore->oldestMessageTime(AStreamJid,AWith);
}

bool SqlMessageStore::hasMessages(const Jid &AStreamJid, const Jid &AContactJid)
{
	waitWrites();
	return FStore->hasMessages(AStreamJid, AContactJid);
}

bool SqlMessageStore::saveRange(const IMessageStoreRange &ARange)
{
	return FStore->saveRange(ARange);
}

void SqlMessageStore::beginBatch()
{
	FStore->beginBatch();
}

void SqlMessageStore::endBatch()
{
	FStore->endBatch();
}

bool SqlMessageStore::makeRecord(IMessageStoreRecord &ARecord, const Jid &AStreamJid, const Message &AMessage,
	bool ADirectionIn, int ASource) const
{
	// Error stanzas and empty bodies are not conversation content.
	if (AMessage.body().isEmpty() || AMessage.type()==Message::Error)
		return false;

	ARecord.streamJid = AStreamJid;
	if (ADirectionIn)
	{
		const Jid from = AMessage.fromJid();
		ARecord.contactJid = Jid(from.bare());
		ARecord.resource = from.resource();
	}
	else
	{
		const Jid to = AMessage.toJid();
		ARecord.contactJid = Jid(to.bare());
		ARecord.resource = to.resource();
	}
	ARecord.directionIn = ADirectionIn;
	ARecord.type = AMessage.type();
	ARecord.serverTime = AMessage.dateTime();
	ARecord.localTime = QDateTime::currentDateTime();
	ARecord.body = AMessage.body();
	ARecord.subject = AMessage.subject();
	ARecord.threadId = AMessage.threadId();

	// XEP-0308 <replace>, XEP-0184 receipts, XEP-0333 markers, XEP-0444
	// reactions and the OMEMO plaintext recovery all reference the id the
	// sending client put on the stanza (the origin id). Store that as the row
	// identity so a correction matches the original by its id and inherits
	// its place in the conversation. The server's XEP-0359 stanza-id is only
	// a fallback for stanzas that carry no id of their own.
	const QDomElement stanzaId = AMessage.stanza().firstElement("stanza-id", NS_STANZA_ID);
	if (!AMessage.id().isEmpty())
		ARecord.stanzaId = AMessage.id();
	else if (!stanzaId.isNull())
		ARecord.stanzaId = stanzaId.attribute("id");
	// XEP-0359 ids stamped by our own server are the identity XEP-0490
	// publishes; keep them separately from the origin id above.
	if (!stanzaId.isNull() && stanzaId.attribute("by")==AStreamJid.bare())
		ARecord.serverStanzaId = stanzaId.attribute("id");

	// The editors add these elements before an outgoing stanza is archived, so
	// the row is born with the correct mark state. Incoming markable messages
	// get the "seen" state; a displayed marker upgrades it to cumulative later.
	if (!AMessage.stanza().firstElement("request",NS_MESSAGE_RECEIPTS).isNull())
	{
		ARecord.receiptState = IMessageStore::ReceiptRequested;
		ARecord.receiptTime = ARecord.serverTime.toSecsSinceEpoch();
	}
	if (!AMessage.stanza().firstElement("markable",NS_MESSAGE_MARKERS).isNull())
	{
		ARecord.displayedState = IMessageStore::DisplayMarkable;
		ARecord.displayedTime = ARecord.serverTime.toSecsSinceEpoch();
	}
	// MAM replays carry the archive id in a data role (set by MamArchive), the
	// only place the <result id=...> wrapper is visible. It also gives the
	// dedup index a second, server-side identity for the same message.
	ARecord.serverId = AMessage.data(MDR_MESSAGE_ARCHIVE_ID).toString();

	// XEP-0308: the id of the message this one supersedes.
	const QDomElement replace = AMessage.stanza().firstElement("replace", NS_MESSAGE_CORRECT);
	if (!replace.isNull())
		ARecord.replacesStanzaId = replace.attribute("id");

	// The OMEMO plugin leaves a status marker in the stanza DOM after decryption
	// (and after marking the outgoing encryption state). Placeholder bodies of
	// the messages which were not decrypted are never stored: the store keeps
	// the peer text only. The archive copies have no marker in their DOM, so the
	// known placeholder texts are rejected as well: the decryption ones keep the
	// "[OMEMO" prefix in every translation, the wire fallback is an untranslated
	// literal, and the "I sent you..." notice is what other clients archive.
	const QDomElement omemoMark = AMessage.stanza().firstElement("omemo", NS_OMEMO_STATUS);
	if (!omemoMark.isNull())
	{
		const QString status = omemoMark.attribute("status");
		if (status=="failed" || status=="untrusted" || status=="identity-changed")
			return false;
		if (status=="encrypted" || status=="blocked" || status=="pending")
		{
			ARecord.encryption = status=="blocked" ? IMessageStore::EncOmemoBlocked : IMessageStore::EncOmemo;
			ARecord.senderDevice = omemoMark.attribute("device").toULongLong();
			ARecord.payloadKey = omemoMark.attribute("payload");
		}
	}
	else
		ARecord.encryption = IMessageStore::EncPlain;

	if (StoreDatabase::isOmemoPlaceholder(ARecord.body))
		return false;

	ARecord.source = ASource;
	return true;
}

void SqlMessageStore::onStoreReadyChanged(bool AReady)
{
	if (!AReady)
		waitWrites();   // never leave queued rows behind when the DB closes
	emit readyChanged(AReady);
	if (AReady)
	{
		migrateMarkStates();
		emit capabilitiesChanged(Jid::null);
	}
}

void SqlMessageStore::migrateMarkStates()
{
	if (FMarksMigrated || FStore==NULL || FStore->legacyMarksMigrated())
		return;
	FMarksMigrated = true;
	QString dir = Options::filesPath();
	if (dir.isEmpty() && FPluginManager != NULL)
		dir = FPluginManager->homePath();
	if (dir.isEmpty())
		return;

	const QString files[] = { QStringLiteral("messagereceipts.state"),
		QStringLiteral("messagechatmarkers.state") };
	for (const QString &file : files)
	{
		QFile state(dir+"/"+file);
		if (!state.open(QIODevice::ReadOnly))
			continue;
		QJsonParseError error;
		const QJsonDocument doc = QJsonDocument::fromJson(state.readAll(),&error);
		if (error.error != QJsonParseError::NoError || !doc.isObject())
		{
			LOG_WARNING(QString("Failed to parse %1 for mark migration: %2").arg(file,error.errorString()));
			continue;
		}
		const bool receipts = file == QStringLiteral("messagereceipts.state");
		int migrated = 0;
		foreach (const QJsonValue &value, doc.object().value(QStringLiteral("messages")).toArray())
		{
			const QJsonObject object = value.toObject();
			const QString messageId = object.value(QStringLiteral("id")).toString();
			const QStringList key = object.value(QStringLiteral("chat")).toString().split('\n');
			if (messageId.isEmpty() || key.count() != 2)
				continue;
			// Both plugins used 0 for pending/requested and 1 for confirmed.
			const bool confirmed = object.value(QStringLiteral("state")).toInt() != 0;
			const qint64 seconds = (qint64)object.value(QStringLiteral("time")).toDouble();
			const QDateTime when = QDateTime::fromSecsSinceEpoch(seconds>0 ? seconds
				: QDateTime::currentSecsSinceEpoch());
			const Jid stream(key.at(0)), contact(key.at(1));
			const bool applied = receipts
				? setMessageReceipt(stream,contact,messageId,
					confirmed ? IMessageStore::ReceiptDelivered : IMessageStore::ReceiptRequested,when)
				: setMessageDisplayed(stream,contact,messageId,
					confirmed ? IMessageStore::Displayed : IMessageStore::DisplayMarkable,when);
			if (applied)
				migrated++;
		}
		LOG_INFO(QString("Message store: migrated %1 marks from %2").arg(migrated).arg(file));
	}
	FStore->setLegacyMarksMigrated();
}

