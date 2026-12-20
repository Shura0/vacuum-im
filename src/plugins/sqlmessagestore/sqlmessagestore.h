#ifndef SQLMESSAGESTORE_H
#define SQLMESSAGESTORE_H

#include <interfaces/ipluginmanager.h>
#include <interfaces/imessagearchiver.h>
#include <interfaces/ioptionsmanager.h>
#include <interfaces/imessagestore.h>
#include <definitions/messagestoredefs.h>
#include <QThread>

#include "storedatabase.h"
#include "storewriter.h"

// The local Dino-style message store: SQLite rows with decrypted plaintext
// bodies, dedup through unique indexes, XEP-0308 corrections resolved at the
// row level and MAM coverage ranges. Registered as an archive engine so
// messagearchiver fans the messages out to it next to filemessagearchive; the
// IMessageStore interface serves the chat history and the sync driver.
class SqlMessageStore :
	public QObject,
	public IPlugin,
	public IArchiveEngine,
	public IMessageStore
{
	Q_OBJECT;
	Q_INTERFACES(IPlugin IArchiveEngine IMessageStore);
	Q_PLUGIN_METADATA(IID "org.vacuum-im.plugins.SqlMessageStore");
public:
	SqlMessageStore();
	~SqlMessageStore();
	//IPlugin
	virtual QObject *instance() { return this; }
	virtual QUuid pluginUuid() const { return QUuid(SQLMESSAGESTORE_UUID); }
	virtual void pluginInfo(IPluginInfo *APluginInfo);
	virtual bool initConnections(IPluginManager *APluginManager, int &AInitOrder);
	virtual bool initObjects();
	virtual bool initSettings();
	virtual bool startPlugin();
	//IArchiveEngine
	virtual QUuid engineId() const;
	virtual QString engineName() const;
	virtual QString engineDescription() const;
	virtual IOptionsDialogWidget *engineSettingsWidget(QWidget *AParent);
	virtual quint32 capabilities(const Jid &AStreamJid = Jid::null) const;
	virtual bool isCapable(const Jid &AStreamJid, quint32 ACapability) const;
	virtual int capabilityOrder(quint32 ACapability, const Jid &AStreamJid = Jid::null) const;
	virtual bool saveMessage(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn);
	virtual bool saveNote(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn);
	virtual QString saveCollection(const Jid &AStreamJid, const IArchiveCollection &ACollection);
	virtual QString loadHeaders(const Jid &AStreamJid, const IArchiveRequest &ARequest);
	virtual QString loadCollection(const Jid &AStreamJid, const IArchiveHeader &AHeader);
	virtual QString removeCollections(const Jid &AStreamJid, const IArchiveRequest &ARequest);
	//IMessageStore
	virtual bool isReady() const;
	virtual qint64 storeMessage(const IMessageStoreRecord &ARecord, int ASource);
	virtual QList<IMessageStoreRecord> loadMessages(const Jid &AStreamJid, const Jid &AContactJid,
		const QDateTime &ABefore = QDateTime(), int ACount = 100);
	virtual bool findMessage(const Jid &AStreamJid, const QString &AId, IMessageStoreRecord &ARecord);
	virtual bool findMessage(const Jid &AStreamJid, const Jid &AContactJid,
		const QString &AId, IMessageStoreRecord &ARecord);
	virtual bool findMessageByTime(const Jid &AStreamJid, const Jid &AContactJid,
		qint64 AServerSeconds, IMessageStoreRecord &ARecord);
	virtual bool setMessageReceipt(const Jid &AStreamJid, const Jid &AContactJid,
		const QString &AStanzaId, int AState, const QDateTime &ATime);
	virtual bool setMessageDisplayed(const Jid &AStreamJid, const Jid &AContactJid,
		const QString &AStanzaId, int AState, const QDateTime &ATime);
	virtual QString pendingMarkerId(const Jid &AStreamJid, const Jid &AWith);
	virtual QString lastDisplayedStanzaId(const Jid &AStreamJid, const Jid &AWith);
	virtual QList<IMessageStoreRange> loadRanges(const Jid &AStreamJid, const Jid &AWith);
	virtual bool isCovered(const Jid &AStreamJid, const Jid &AWith,
		const QDateTime &AFrom, const QDateTime &ATo);
	virtual QDateTime oldestMessageTime(const Jid &AStreamJid, const Jid &AWith);
	virtual bool hasMessages(const Jid &AStreamJid, const Jid &AContactJid);
	virtual bool saveRange(const IMessageStoreRange &ARange);
	virtual void beginBatch();
	virtual void endBatch();
signals:
	//IArchiveEngine
	void capabilitiesChanged(const Jid &AStreamJid);
	void requestFailed(const QString &AId, const XmppError &AError);
	void headersLoaded(const QString &AId, const QList<IArchiveHeader> &AHeaders);
	void collectionSaved(const QString &AId, const IArchiveCollection &ACollection);
	void collectionLoaded(const QString &AId, const IArchiveCollection &ACollection);
	void collectionsRemoved(const QString &AId, const IArchiveRequest &ARequest);
	//IMessageStore
	void readyChanged(bool AReady);
protected:
	bool makeRecord(IMessageStoreRecord &ARecord, const Jid &AStreamJid, const Message &AMessage,
		bool ADirectionIn, int ASource) const;
	// Resolves the account a displayed message belongs to: our jid is `to` for
	// an incoming and `from` for an outgoing message.
	Jid streamFor(const Message &AMessage, bool ADirectionIn) const;
	// A history read answered by loadHeaders, kept until loadCollection serves
	// its collection. Keyed by (with, start) which the archiver echoes back.
	struct PendingRead {
		Jid streamJid;
		IArchiveRequest request;
		IArchiveCollection collection;
	};
	QString pendingKey(const Jid &AStreamJid, const IArchiveHeader &AHeader) const;
	Message recordToMessage(const IMessageStoreRecord &ARecord) const;
protected slots:
	void onStoreReadyChanged(bool AReady);
	void migrateMarkStates();
	void onBatchWritten(int AStored, int ATotal, const QString &AError);
	void onOptionChanged(const OptionsNode &ANode);
private:
	bool storeEnabled() const;
	void enqueueWrite(const IMessageStoreRecord &ARecord);
	void flushWrites();
	void waitWrites();
	// The receipts/chat markers plugins kept their state in JSON files before
	// v6; import it once into the message rows (forward-only, idempotent).
	bool FMarksMigrated;
private:
	IPluginManager *FPluginManager;
	IMessageArchiver *FArchiver;
	IOptionsManager *FOptionsManager;
	StoreDatabase *FStore;
	QThread FWriteThread;
	StoreWriter *FWriter;
	QTimer FWriteTimer;
	QList<IMessageStoreRecord> FPendingWrites;
	// One queue per group key: several windows may request the same
	// conversation concurrently (a chat window and the Conversation History
	// view). Every loadHeaders() queues its own copy of every day group and
	// every loadCollection() dequeues exactly one, so a concurrent request can
	// no longer take the other's entry and stall its history load.
	QHash<QString, QList<PendingRead> > FPendingReads;
};

#endif // SQLMESSAGESTORE_H
