// Offscreen check of the store continuation: a long conversation is emitted
// as several collections instead of being cut at 2000 rows; the archiver then
// stops loading them once maxItems is satisfied.
#include <QCoreApplication>
#include <QEventLoop>
#include <QFile>
#include <QDateTime>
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

	const QString path = "/tmp/opencode/store_paging_test.db";
	QFile::remove(path);
	const Jid stream("me@xmp.org"), peer("peer@xmp.org");

	SqlMessageStore store;
	CHECK(store.FStore->open(path),"store opens");

	QList<IMessageStoreRecord> batch;
	for (int i=0; i<2500; i++)
	{
		IMessageStoreRecord r;
		r.streamJid = stream;
		r.contactJid = peer;
		r.directionIn = true;
		r.stanzaId = QString("row-%1").arg(i);
		r.body = QString("message %1").arg(i);
		r.serverTime = QDateTime::fromSecsSinceEpoch(1000+i);
		r.localTime = r.serverTime;
		batch.append(r);
	}
	CHECK(store.FStore->insertMessagesBatch(batch)==2500,"2500 rows inserted");

	IArchiveRequest request;
	request.with = peer;
	request.maxItems = 0xFFFFFFFF;
	QList<IArchiveHeader> headers;
	QObject::connect(&store,&SqlMessageStore::headersLoaded,[&](const QString &,const QList<IArchiveHeader> &AH){ headers=AH; });
	const QString hid = store.loadHeaders(stream,request);
	CHECK(!hid.isEmpty(),"headers request accepted");
	pump();
	CHECK(headers.count()>=3,"long conversation split into several collections");

	int total=0;
	for (const IArchiveHeader &header : headers)
	{
		IArchiveCollection collection;
		QObject::connect(&store,&SqlMessageStore::collectionLoaded,
			[&](const QString &,const IArchiveCollection &AC){ collection=AC; });
		const QString cid = store.loadCollection(stream,header);
		CHECK(!cid.isEmpty(),"collection request accepted");
		pump();
		total += collection.body.messages.count();
	}
	CHECK(total==2500,"all 2500 rows reachable through the collections");

	// A chat asks for only 20: the store reads exactly that tail, so no
	// continuation is needed there - paging matters for unbounded reads.
	request.maxItems = 20;
	headers.clear();
	QObject::connect(&store,&SqlMessageStore::headersLoaded,[&](const QString &,const QList<IArchiveHeader> &AH){ headers=AH; });
	store.loadHeaders(stream,request);
	pump();
	int capped=0;
	for (const IArchiveHeader &header : headers)
	{
		IArchiveCollection collection;
		QObject::connect(&store,&SqlMessageStore::collectionLoaded,
			[&](const QString &,const IArchiveCollection &AC){ collection=AC; });
		store.loadCollection(stream,header);
		pump();
		capped += collection.body.messages.count();
	}
	CHECK(capped==20,"capped chat request returns exactly its 20 messages");

	QMetaObject::invokeMethod(store.FWriter,"close",Qt::BlockingQueuedConnection);
	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
