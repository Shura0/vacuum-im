// Offscreen check of store retention: only rows older than the configured
// number of days are dropped, zero is a no-op, and the database stays usable
// after the VACUUM.
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <cstdio>
#include "storedatabase.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static IMessageStoreRecord rec(const QString &AId, int ADaysAgo)
{
	IMessageStoreRecord r;
	r.streamJid = Jid("me@xmp.org");
	r.contactJid = Jid("peer@xmp.org");
	r.directionIn = true;
	r.stanzaId = AId;
	r.body = "body " + AId;
	r.serverTime = QDateTime::currentDateTime().addDays(-ADaysAgo);
	r.localTime = r.serverTime;
	return r;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QString path = "/tmp/opencode/retention_test.db";
	QFile::remove(path);
	StoreDatabase db;
	CHECK(db.open(path),"store opens");

	QList<IMessageStoreRecord> batch;
	batch << rec("old",40) << rec("recent",1);
	CHECK(db.insertMessagesBatch(batch)==2,"rows inserted");

	CHECK(db.applyRetention(0)==0,"zero days is a no-op");
	CHECK(db.loadMessages(Jid("me@xmp.org"),Jid("peer@xmp.org"),QDateTime(),100).count()==2,
		"both rows survive the no-op");

	CHECK(db.applyRetention(30)==1,"one old row removed");
	const Jid stream("me@xmp.org"), peer("peer@xmp.org");
	CHECK(db.loadMessages(stream,peer,QDateTime(),100).count()==1,"recent row kept");
	CHECK(db.loadMessages(stream,peer,QDateTime(),100).first().stanzaId=="recent",
		"the kept row is the recent one");

	db.close();
	StoreDatabase reopened;
	CHECK(reopened.open(path),"database still opens after VACUUM");
	CHECK(reopened.loadMessages(stream,peer,QDateTime(),100).count()==1,"data survived VACUUM");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
