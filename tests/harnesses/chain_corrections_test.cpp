// Offscreen check of transitive XEP-0308 chains: when a second edit references
// the previous edit instead of the original, the conversation must still show
// exactly one visible row - the newest edit at the original's timestamp.
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <cstdio>
#include "storedatabase.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static IMessageStoreRecord rec(const QString &AId, const QString &ABody, qint64 ATime,
	const QString &AReplace = QString())
{
	IMessageStoreRecord r;
	r.streamJid = Jid("me@xmp.org");
	r.contactJid = Jid("peer@xmp.org");
	r.directionIn = true;
	r.stanzaId = AId;
	if (!AReplace.isEmpty())
		r.replacesStanzaId = AReplace;
	r.body = ABody;
	r.serverTime = QDateTime::fromSecsSinceEpoch(ATime);
	r.localTime = r.serverTime;
	return r;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QString path = "/tmp/opencode/chain_corrections_test.db";
	QFile::remove(path);
	StoreDatabase db;
	CHECK(db.open(path),"store opens");
	const Jid stream("me@xmp.org"), peer("peer@xmp.org");

	// A well-formed chain M <- C1: one visible edit.
	QList<IMessageStoreRecord> first;
	first << rec("m1","original one",1000)
	      << rec("c1","edit one",1001,"m1");
	CHECK(db.insertMessagesBatch(first)==2,"simple correction batch stored");
	QList<IMessageStoreRecord> visible = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),
		Qt::AscendingOrder,20);
	CHECK(visible.count()==1 && visible.first().body=="edit one",
		"simple chain keeps only the edit visible");

	// A chained edit C2 -> C1 -> M: the intermediate C1 must be hidden too.
	QList<IMessageStoreRecord> second;
	second << rec("m2","original two",2000)
	       << rec("c2a","edit two a",2001,"m2")
	       << rec("c2b","edit two b",2002,"c2a");
	CHECK(db.insertMessagesBatch(second)==3,"chained correction batch stored");
	visible = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,20);
	CHECK(visible.count()==2,"two conversations keep one visible row each");
	bool newestFound = false;
	for (const IMessageStoreRecord &r : visible)
		if (r.body=="edit two b")
			newestFound = true;
	CHECK(newestFound,"newest chained edit is visible");
	bool intermediateVisible = false;
	for (const IMessageStoreRecord &r : visible)
		if (r.body=="edit two a")
			intermediateVisible = true;
	CHECK(!intermediateVisible,"intermediate edit is hidden");

	// The visible edit inherits the original's timestamp, not the edit's.
	for (const IMessageStoreRecord &r : visible)
		if (r.body=="edit two b")
			CHECK(r.serverTime.toSecsSinceEpoch()==2000,
				"chained edit inherits the original timestamp");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
