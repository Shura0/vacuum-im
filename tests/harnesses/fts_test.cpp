// Offscreen check of the FTS5 search path: Cyrillic case-insensitivity,
// prefix queries, hidden correction rows excluded, migration idempotency.
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QSqlDatabase>
#include <QDebug>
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
	r.replacesStanzaId = AReplace;
	r.body = ABody;
	r.serverTime = QDateTime::fromSecsSinceEpoch(ATime);
	r.localTime = r.serverTime;
	return r;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QString path = "/tmp/opencode/fts_test.db";
	QFile::remove(path);
	StoreDatabase db;
	CHECK(db.open(path),"store opens with FTS5 migration");
	CHECK(db.fts5Available(),"FTS5 is available in this Qt build");

	const Jid stream("me@xmp.org"), peer("peer@xmp.org");
	QList<IMessageStoreRecord> batch;
	batch << rec("a","Привет мир",1000)
	      << rec("b","привет ещё раз",1001)
	      << rec("c","ёж в лесу",1002)
	      << rec("d","hello world",1003);
	CHECK(db.insertMessagesBatch(batch)==4,"batch inserted");

	typedef QList<IMessageStoreRecord> List;
	List hits = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("ПРИВЕТ"));
	CHECK(hits.count()==2,"uppercase Cyrillic query finds both case variants");
	hits = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("прив*"));
	CHECK(hits.count()==2,"prefix query works");
	hits = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("ёж"));
	CHECK(hits.count()==1,"yo/ezh search works");

	// A text search must not return status lines/call notes in either path.
	IMessageStoreRecord note = rec("n1"," uniqueword note",1004);
	note.isNote = true;
	CHECK(db.insertMessage(note)>0,"note stored");
	hits = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("uniqueword"));
	CHECK(hits.count()==0 && hits.isEmpty(),"FTS text search excludes notes");
	hits = db.searchByLike(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("uniqueword"));
	CHECK(hits.isEmpty(),"LIKE text search excludes notes too");

	// A correction hides the old row; its unique word must vanish from search.
	QList<IMessageStoreRecord> chain;
	chain << rec("e","уникальноеслово original",1010)
	      << rec("f","уникальноеслово edited",1011,"e");
	CHECK(db.insertMessagesBatch(chain)==2,"correction batch inserted");
	hits = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("original"));
	CHECK(hits.isEmpty(),"hidden original is excluded from search");
	hits = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("edited"));
	CHECK(hits.count()==1,"visible edit is searchable");

	// The page direction must follow the request order in the FTS path as it
	// does in the LIKE fallback: a capped descending search returns the newest
	// maxItems matches, the outer pass restores the canonical ascending.
	QList<IMessageStoreRecord> more;
	more << rec("g","привет три",2000)
	     << rec("h","привет четыре",2001)
	     << rec("i","привет пять",2002);
	CHECK(db.insertMessagesBatch(more)==3,"more matching rows inserted");
	// Visible 'привет' matches now: a(1000), b(1001), g(2000), h(2001), i(2002).
	List newest = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::DescendingOrder,2,QStringLiteral("привет"));
	CHECK(newest.count()==2,"a capped descending FTS search returns one page");
	CHECK(newest.first().stanzaId=="h" && newest.last().stanzaId=="i",
		"a capped descending FTS search returns the newest matches in ascending output");
	List oldest = db.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,2,QStringLiteral("привет"));
	CHECK(oldest.count()==2 && oldest.first().stanzaId=="a" && oldest.last().stanzaId=="b",
		"a capped ascending FTS search still returns the oldest matches");

	db.close();
	StoreDatabase reopened;
	CHECK(reopened.open(path),"reopen after v5 migration");
	hits = reopened.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("привет"));
	CHECK(hits.count()==5,"search index survives reopen");
	reopened.close();

	// A v5-stamped database created on a build without FTS5 has no index. The
	// version alone cannot express that, so opening it on an FTS5 build must
	// recreate the table and rebuild it from the existing rows.
	{
		QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),QStringLiteral("fts_drop"));
		raw.setDatabaseName(path);
		CHECK(raw.open(),"raw connection opens");
		raw.exec(QStringLiteral("DROP TABLE IF EXISTS message_fts"));
		raw.close();
	}
	QSqlDatabase::removeDatabase(QStringLiteral("fts_drop"));

	StoreDatabase repaired;
	CHECK(repaired.open(path),"reopen recreates a missing FTS index");
	hits = repaired.loadMessagesRange(stream,peer,QDateTime(),QDateTime(),Qt::AscendingOrder,50,QStringLiteral("привет"));
	CHECK(hits.count()==5,"search works after the index was rebuilt");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
