// Offscreen check of the pin refinement: when a fresh chat window has no
// lower bound, pinHistoryRequest must use the store's oldest visible row as
// the effective start of the coverage check, and leave the request alone.
#include <QCoreApplication>
#include <QDateTime>
#include <cstdio>

#define private public
#define protected public
#include "chatmessagehandler.h"
#undef protected
#undef private

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static IMessageStoreRecord rec(qint64 t)
{
	IMessageStoreRecord r;
	r.serverTime = QDateTime::fromSecsSinceEpoch(t);
	r.localTime = r.serverTime;
	return r;
}

class FakeStore : public IMessageStore
{
public:
	bool ready = true;
	bool has = true;
	int tailCount = 0;
	QDateTime oldest = QDateTime::fromSecsSinceEpoch(1000);
	QDateTime coveredFrom;
	bool covered = true;
	QObject *instance() override { return &obj; }
	bool isReady() const override { return ready; }
	qint64 storeMessage(const IMessageStoreRecord &, int) override { return 0; }
	QList<IMessageStoreRecord> loadMessages(const Jid &, const Jid &, const QDateTime &, int) override
	{ QList<IMessageStoreRecord> out; for (int i=0; i<tailCount; i++) out.append(rec(1000+i)); return out; }
	bool findMessage(const Jid &, const QString &, IMessageStoreRecord &) override { return false; }
	bool findMessage(const Jid &, const Jid &, const QString &, IMessageStoreRecord &) override { return false; }
	bool findMessageByTime(const Jid &, const Jid &, qint64, IMessageStoreRecord &) override { return false; }
	bool setMessageReceipt(const Jid &, const Jid &, const QString &, int, const QDateTime &) override { return false; }
	bool setMessageDisplayed(const Jid &, const Jid &, const QString &, int, const QDateTime &) override { return false; }
	QString pendingMarkerId(const Jid &, const Jid &) override { return QString(); }
	QString lastDisplayedStanzaId(const Jid &, const Jid &) override { return QString(); }
	bool isCovered(const Jid &, const Jid &, const QDateTime &AFrom, const QDateTime &) override
	{ coveredFrom = AFrom; return covered; }
	QDateTime oldestMessageTime(const Jid &, const Jid &) override { return oldest; }
	QList<IMessageStoreRange> loadRanges(const Jid &, const Jid &) override { return {}; }
	bool hasMessages(const Jid &, const Jid &) override { return has; }
	bool saveRange(const IMessageStoreRange &) override { return true; }
	void beginBatch() override {}
	void endBatch() override {}
protected:
	void readyChanged(bool) override {}
private:
	QObject obj;
};

class FakeEngine : public IArchiveEngine
{
public:
	QObject *instance() override { return &obj; }
	QUuid engineId() const override { return QUuid("11111111-1111-1111-1111-111111111111"); }
	QString engineName() const override { return "fake"; }
	QString engineDescription() const override { return "fake"; }
	IOptionsDialogWidget *engineSettingsWidget(QWidget *) override { return nullptr; }
	quint32 capabilities(const Jid &) const override { return ArchiveManagement; }
	bool isCapable(const Jid &, quint32) const override { return true; }
	int capabilityOrder(quint32, const Jid &) const override { return 400; }
	bool saveMessage(const Jid &, const Message &, bool) override { return true; }
	bool saveNote(const Jid &, const Message &, bool) override { return true; }
	QString saveCollection(const Jid &, const IArchiveCollection &) override { return QString(); }
	QString loadHeaders(const Jid &, const IArchiveRequest &) override { return QString(); }
	QString loadCollection(const Jid &, const IArchiveHeader &) override { return QString(); }
	QString removeCollections(const Jid &, const IArchiveRequest &) override { return QString(); }
protected:
	void capabilitiesChanged(const Jid &) override {}
	void requestFailed(const QString &, const XmppError &) override {}
	void headersLoaded(const QString &, const QList<IArchiveHeader> &) override {}
	void collectionSaved(const QString &, const IArchiveCollection &) override {}
	void collectionLoaded(const QString &, const IArchiveCollection &) override {}
	void collectionsRemoved(const QString &, const IArchiveRequest &) override {}
private:
	QObject obj;
};

class FakeArchiver : public IMessageArchiver
{
public:
	FakeEngine engine;
	QObject *instance() override { return &obj; }
	bool isReady(const Jid &) const override { return true; }
	QString archiveDirPath(const Jid &) const override { return QString(); }
	QWidget *showArchiveWindow(const QMultiMap<Jid,Jid> &) override { return nullptr; }
	bool isArchivingAllowed(const Jid &, const Jid &, const QString &) const override { return true; }
	IArchiveStreamPrefs archivePrefs(const Jid &) const override { return IArchiveStreamPrefs(); }
	IArchiveItemPrefs archiveItemPrefs(const Jid &, const Jid &, const QString &) const override { return IArchiveItemPrefs(); }
	bool submitMessage(const Jid &, const Message &, bool, int) override { return true; }
	bool saveMessage(const Jid &, const Jid &, const Message &) override { return true; }
	bool saveNote(const Jid &, const Jid &, const QString &, const QString &) override { return true; }
	QString loadMessages(const Jid &, const IArchiveRequest &) override { return QString(); }
	QString loadHeaders(const Jid &, const IArchiveRequest &) override { return QString(); }
	QString loadCollection(const Jid &, const IArchiveHeader &) override { return QString(); }
	QString removeCollections(const Jid &, const IArchiveRequest &) override { return QString(); }
	void elementToCollection(const Jid &, const QDomElement &, IArchiveCollection &) const override {}
	void collectionToElement(const IArchiveCollection &, QDomElement &, const QString &) const override {}
	void insertArchiveHandler(int, IArchiveHandler *) override {}
	void removeArchiveHandler(int, IArchiveHandler *) override {}
	quint32 totalCapabilities(const Jid &) const override { return 0; }
	QList<IArchiveEngine *> archiveEngines() const override { return {}; }
	IArchiveEngine *findArchiveEngine(const QUuid &) const override { return const_cast<FakeEngine *>(&engine); }
	bool isArchiveEngineEnabled(const QUuid &) const override { return true; }
	void setArchiveEngineEnabled(const QUuid &, bool) override {}
	void registerArchiveEngine(IArchiveEngine *) override {}
protected:
	void requestCompleted(const QString &) override {}
	void requestFailed(const QString &, const XmppError &) override {}
	void archivePrefsOpened(const Jid &) override {}
	void archivePrefsChanged(const Jid &) override {}
	void archivePrefsClosed(const Jid &) override {}
	void messagesLoaded(const QString &, const IArchiveCollectionBody &) override {}
	void headersLoaded(const QString &, const QList<IArchiveHeader> &) override {}
	void collectionLoaded(const QString &, const IArchiveCollection &) override {}
	void collectionsRemoved(const QString &, const IArchiveRequest &) override {}
	void totalCapabilitiesChanged(const Jid &) override {}
	void archiveEngineRegistered(IArchiveEngine *) override {}
	void archiveEngineEnableChanged(const QUuid &, bool) override {}
private:
	QObject obj;
};

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const Jid own("me@xmp.org/home"), peer("peer@xmp.org");

	ChatMessageHandler handler;
	FakeStore store;
	FakeArchiver archiver;
	handler.FMessageStore = &store;
	handler.FMessageArchiver = &archiver;
	handler.FMessageStoreEngineId = archiver.engine.engineId();

	IArchiveRequest request;
	request.with = peer;
	request.maxItems = 0;   // unbounded: exercise the explicit/coverage branch
	const QDateTime old = QDateTime::fromSecsSinceEpoch(5000);  // explicit lower bound
	request.start = old;
	request.end = QDateTime::currentDateTime();
	CHECK(handler.pinHistoryRequest(own,request),"pin with an explicit start");
	CHECK(store.coveredFrom==old,"an explicit start is used as-is");

	request.start = QDateTime();  // fresh window: no lower bound
	request.engineId = QUuid::createUuid();
	CHECK(handler.pinHistoryRequest(own,request),"fresh window is pinned");
	CHECK(store.coveredFrom==store.oldest,"oldest stored row is the effective start");
	CHECK(request.start.isValid()==false,"the request itself is left untouched");
	CHECK(request.engineId==handler.FMessageStoreEngineId,"engine id is set after a successful pin");

	store.oldest = QDateTime();     // no rows at all
	CHECK(!handler.pinHistoryRequest(own,request),"no rows -> no pin");
	CHECK(request.engineId.isNull(),"failed pin leaves no engine id");

	store.oldest = QDateTime::fromSecsSinceEpoch(1000);
	store.covered = false;          // a hole in coverage
	CHECK(!handler.pinHistoryRequest(own,request),"uncovered window -> no pin (MAM merges)");

	// A fresh window with maxItems: the store's own tail decides, not ranges.
	IArchiveRequest tail;
	tail.with = peer;
	tail.end = QDateTime::currentDateTime();
	tail.maxItems = 20;
	store.covered = false;
	store.coveredFrom = QDateTime();
	store.tailCount = 20;
	CHECK(handler.pinHistoryRequest(own,tail),"complete tail -> pinned");
	CHECK(!store.coveredFrom.isValid(),"coverage check skipped for a fresh window");
	CHECK(tail.engineId==handler.FMessageStoreEngineId,"engine id set on the fresh-window pin");
	store.tailCount = 19;
	CHECK(!handler.pinHistoryRequest(own,tail),"short tail -> no pin, MAM fills the gap");
	CHECK(tail.engineId.isNull(),"failed pin clears the engine id");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
