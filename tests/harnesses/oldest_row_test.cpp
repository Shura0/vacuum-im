// Offscreen check of StoreDatabase::oldestMessageTime: returns the oldest
// visible conversation row, ignoring hidden corrections and status notes.
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <cstdio>
#include "storedatabase.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static IMessageStoreRecord rec(const QString &AId, qint64 ATime, const QString &ABody,
	const QString &AReplace = QString(), bool ANote = false)
{
	IMessageStoreRecord r;
	r.streamJid = Jid("me@xmp.org");
	r.contactJid = Jid("peer@xmp.org");
	r.directionIn = true;
	r.stanzaId = AId;
	r.replacesStanzaId = AReplace;
	r.body = ABody;
	r.isNote = ANote;
	r.serverTime = QDateTime::fromSecsSinceEpoch(ATime);
	r.localTime = r.serverTime;
	return r;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QString path = "/tmp/opencode/oldest_row_test.db";
	QFile::remove(path);
	StoreDatabase db;
	CHECK(db.open(path),"store opens");
	const Jid stream("me@xmp.org"), peer("peer@xmp.org");
	CHECK(!db.oldestMessageTime(stream,peer).isValid(),"empty store -> invalid time");

	QList<IMessageStoreRecord> batch;
	batch << rec("late",3000,"latest")
	      << rec("old",1000,"oldest")
	      << rec("note",500,"status note",QString(),true);
	CHECK(db.insertMessagesBatch(batch)==3,"rows inserted");
	CHECK(db.oldestMessageTime(stream,peer)==QDateTime::fromSecsSinceEpoch(1000),
		"oldest visible row, notes ignored");

	QList<IMessageStoreRecord> edit;
	edit << rec("e1",900,"old original")
	     << rec("e2",1100,"edited", "e1");
	CHECK(db.insertMessagesBatch(edit)==2,"correction chain inserted");
	CHECK(db.oldestMessageTime(stream,peer)==QDateTime::fromSecsSinceEpoch(900),
		"visible edit inherits the original time and becomes the lower bound");

	CHECK(!db.oldestMessageTime(stream,Jid("other@xmp.org")).isValid(),
		"other conversation has no rows");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
