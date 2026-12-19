// Offscreen check of the store engine's pending-read queue: two windows may
// request the same conversation concurrently (a chat window and the
// Conversation History view). Every loadHeaders() queues its own copy of each
// day group and every loadCollection() dequeues exactly one, so a concurrent
// request can no longer take the other's entry and stall its history load.
#include <QCoreApplication>
#include <QDateTime>
#include <QDomDocument>
#include <QEventLoop>
#include <QFile>
#include <QTimer>
#include <cstdio>

#define private public
#define protected public
#include "sqlmessagestore.h"
#undef protected
#undef private

#include <definitions/optionvalues.h>
#include <utils/options.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static void pump()
{
	QEventLoop loop;
	QTimer::singleShot(0,&loop,&QEventLoop::quit);
	loop.exec();
}

static IMessageStoreRecord rec(const QString &AId, const QString &ABody, qint64 ATime)
{
	IMessageStoreRecord r;
	r.streamJid = Jid("me@xmp.org");
	r.contactJid = Jid("peer@xmp.org");
	r.directionIn = true;
	r.stanzaId = AId;
	r.body = ABody;
	r.serverTime = QDateTime::fromSecsSinceEpoch(ATime);
	r.localTime = r.serverTime;
	return r;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	qRegisterMetaType<IMessageStoreRecord>("IMessageStoreRecord");
	qRegisterMetaType<QList<IMessageStoreRecord>>("QList<IMessageStoreRecord>");
	QDomDocument optionsDoc;
	optionsDoc.appendChild(optionsDoc.createElement("options"));
	Options::setOptions(optionsDoc,"/tmp/opencode",QByteArray());
	Options::node(OPV_HISTORY_LOCALSTORE).setValue(true);
	Options::node(OPV_HISTORY_LOCALFORMAT).setValue("sql");

	const QString path = "/tmp/opencode/store_pending_test.db";
	QFile::remove(path);
	const Jid stream("me@xmp.org"), peer("peer@xmp.org");

	SqlMessageStore store;
	CHECK(store.FStore->open(path),"store opens");

	QList<IMessageStoreRecord> batch;
	batch << rec("m1","history body one",1000) << rec("m2","history body two",1001)
	      << rec("m3","history body three",1002);
	CHECK(store.FStore->insertMessagesBatch(batch)==3,"three rows of one day inserted");

	// Two windows ask for the same conversation before either request's
	// collections are consumed (loadHeaders is synchronous, the archiver's
	// reaction is deferred - that is the whole race window).
	IArchiveRequest request;
	request.with = peer;
	request.maxItems = 0xFFFFFFFF;
	QList<QList<IArchiveHeader> > headerSets;
	QObject::connect(&store,&SqlMessageStore::headersLoaded,
		[&](const QString &,const QList<IArchiveHeader> &AH){ headerSets.append(AH); });

	const QString hid1 = store.loadHeaders(stream,request);
	const QString hid2 = store.loadHeaders(stream,request);
	CHECK(!hid1.isEmpty() && !hid2.isEmpty(),"both concurrent requests accepted");
	pump();
	CHECK(headerSets.count()==2 && headerSets.at(0).count()==1 && headerSets.at(1).count()==1,
		"each request got its own header list");
	CHECK(store.FPendingReads.value(store.pendingKey(stream,headerSets.at(0).at(0))).count()==2,
		"the group key holds one queued copy per concurrent request");

	// The archiver of each window walks the same header: both collections
	// must be served, one dequeued copy per request.
	QList<IArchiveCollection> served;
	QObject::connect(&store,&SqlMessageStore::collectionLoaded,
		[&](const QString &,const IArchiveCollection &AC){ served.append(AC); });
	const IArchiveHeader &header = headerSets.at(0).at(0);
	const QString cid1 = store.loadCollection(stream,header);
	const QString cid2 = store.loadCollection(stream,header);
	CHECK(!cid1.isEmpty() && !cid2.isEmpty(),"both concurrent collection requests accepted");
	pump();
	CHECK(served.count()==2,"both requests were served their own collection");
	CHECK(served.at(0).body.messages.count()==3 && served.at(1).body.messages.count()==3,
		"each served collection is complete");
	CHECK(store.FPendingReads.isEmpty(),"the queue is empty after both requests were served");

	// A third request for the exhausted queue is rejected instead of stalling.
	const QString cid3 = store.loadCollection(stream,header);
	CHECK(cid3.isEmpty(),"an exhausted group is rejected, not stalled");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
