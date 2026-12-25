// Offscreen check of the OMEMO mark state of stored rows. A store-served row carries
// no envelope and no <omemo status> marker of its own: its padlock is rebuilt from the
// encryption column. When one message is delivered twice (live stanza, carbon, MAM
// replay) the copy that knows it was OMEMO must win, otherwise a genuinely encrypted
// message is rendered with the red "not encrypted" open padlock. Also checks that the
// OMEMO notice texts other clients archive instead of the peer text never become rows.
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <cstdio>
#include "storedatabase.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static const Jid kStream("me@xmp.org");
static const Jid kPeer("peer@xmp.org");

static IMessageStoreRecord rec(const QString &AId, qint64 ATime, const QString &ABody,
	int AEncryption = IMessageStore::EncPlain, int ASource = IMessageStore::SourceLive,
	const QString &AReplaces = QString())
{
	IMessageStoreRecord r;
	r.streamJid = kStream;
	r.contactJid = kPeer;
	r.directionIn = true;
	r.stanzaId = AId;
	r.replacesStanzaId = AReplaces;
	r.body = ABody;
	r.encryption = AEncryption;
	r.senderDevice = AEncryption > IMessageStore::EncPlain ? 1195240044 : 0;
	r.source = ASource;
	r.serverTime = QDateTime::fromSecsSinceEpoch(ATime);
	r.localTime = r.serverTime;
	return r;
}

// What the history serving hands to the UI: the visible rows only.
struct Served
{
	int plain;
	int omemo;
	int total;
};

static Served served(StoreDatabase &AStore, const QString &ABody)
{
	Served out = {0, 0, 0};
	const QList<IMessageStoreRecord> rows = AStore.loadMessages(kStream, kPeer,
		QDateTime::currentDateTime().addDays(365), 200);
	for (const IMessageStoreRecord &row : rows)
	{
		if (row.body != ABody)
			continue;
		out.total++;
		if (row.encryption > IMessageStore::EncPlain)
			out.omemo++;
		else
			out.plain++;
	}
	return out;
}

static int countAll(StoreDatabase &AStore, const QString &ABody)
{
	// visible rows only; a purged row is simply absent from the load
	Served s = served(AStore, ABody);
	return s.total;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QString path = "/tmp/opencode/mark_dedup_test.db";
	const QString body = QStringLiteral("Отлично, отправка пошла");
	QFile::remove(path);

	// --- the placeholder notices are recognized, real text is not
	CHECK(StoreDatabase::isOmemoPlaceholder(QStringLiteral("This message is OMEMO encrypted.")),
		"bare Conversations/Snikket notice is a placeholder");
	CHECK(StoreDatabase::isOmemoPlaceholder(QStringLiteral("[This message is OMEMO encrypted]\n")),
		"bracketed Gajim notice is a placeholder");
	CHECK(StoreDatabase::isOmemoPlaceholder(QStringLiteral("[OMEMO] message could not be decrypted")),
		"local decryption placeholder is a placeholder");
	CHECK(!StoreDatabase::isOmemoPlaceholder(QStringLiteral("I got an OMEMO encrypted message from him")),
		"real text mentioning OMEMO is not a placeholder");

	// --- the informed copy arrives after a marker-less one: the stored row upgrades
	{
		StoreDatabase db;
		CHECK(db.open(path), "store opens");
		CHECK(db.insertMessage(rec("plain-copy",1000,body)) > 0, "marker-less copy stored");
		CHECK(db.insertMessage(rec("carbon-copy",1001,body,IMessageStore::EncOmemo,IMessageStore::SourceCarbon)) == -1,
			"the re-delivery is not stored twice");
		const Served s = served(db, body);
		CHECK(s.omemo == 1 && s.plain == 0, "the kept row knows the message was OMEMO (no red open padlock)");
		db.close();
	}

	// --- the marker-less copy arrives second: it must not resurrect a plain row
	{
		StoreDatabase db;
		db.open(path);
		db.insertMessage(rec("live-again",2000,"К Марку завтра в 11",IMessageStore::EncOmemo));
		db.insertMessage(rec("archive-again",2001,"К Марку завтра в 11",IMessageStore::EncPlain,IMessageStore::SourceArchive));
		const Served s = served(db, QStringLiteral("К Марку завтра в 11"));
		CHECK(s.omemo == 1 && s.plain == 0, "a later marker-less replay does not replace the informed row");
		db.close();
	}

	// --- legacy rows written before these rules existed: reopening must heal them
	{
		QFile::remove(path);
		{
			// Let the store build its own schema, then bypass insertMessage() with
			// raw rows to reproduce the state an old build left behind.
			StoreDatabase maker;
			maker.open(path);
			maker.close();

			QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE","mark_dedup_legacy");
			db.setDatabaseName(path);
			if (!db.open()) { printf("FAIL  legacy db open\n"); return 1; }
			bool inserted = true;
			{
				QSqlQuery q(db);
				if (!q.exec("SELECT count(*) FROM pragma_table_info('message')") || !q.next() || q.value(0).toInt() < 20)
				{ printf("FAIL  store schema not created\n"); return 1; }
				// Simulate a database written by a build before the one-time
				// cleanups existed: no store_meta flags yet.
				q.exec("DROP TABLE IF EXISTS store_meta");
				// local_time is NOT NULL in the schema: omitting it made every
				// insert fail silently and turned these checks into no-ops.
				const char *rows[] = {
					// The informed live row, hidden by the old "keep the earliest row" pass.
					"INSERT INTO message (account,contact,direction,server_time,local_time,body,stanza_id,encryption,source,hidden,added)"
					" VALUES ('me@xmp.org','peer@xmp.org',1,3000,3000,'Тест','informed',1,0,1,6000)",
					// The archive copy of the same delivery: visible and classified plain.
					"INSERT INTO message (account,contact,direction,server_time,local_time,body,stanza_id,encryption,source,hidden,added)"
					" VALUES ('me@xmp.org','peer@xmp.org',1,3000,3000,'Тест','archive-copy',0,2,0,6001)",
					// An archived OMEMO notice that survived the old writer.
					"INSERT INTO message (account,contact,direction,server_time,local_time,body,stanza_id,encryption,source,hidden,added)"
					" VALUES ('me@xmp.org','peer@xmp.org',1,3100,3100,'This message is OMEMO encrypted.','notice',0,2,0,6002)",
					// The same sentence sent on purpose: real content, must survive.
					"INSERT INTO message (account,contact,direction,server_time,local_time,body,stanza_id,encryption,source,hidden,added)"
					" VALUES ('me@xmp.org','peer@xmp.org',1,3200,3200,'I got an OMEMO encrypted message from him','mention',1,0,0,6003)"
				};
				for (const char *row : rows)
				{
					if (!q.exec(row))
					{
						printf("FAIL  legacy row insert: %s\n",q.lastError().text().toUtf8().constData());
						inserted = false;
					}
				}
			}
			db.close();
			db = QSqlDatabase();   // release the handle before removing the connection
			QSqlDatabase::removeDatabase("mark_dedup_legacy");
			if (!inserted)
				return 1;
		}

		StoreDatabase db;
		CHECK(db.open(path), "legacy store opens and migrates");
		const Served healed = served(db, QStringLiteral("Тест"));
		CHECK(healed.omemo == 1 && healed.plain == 0, "migration serves the informed copy, not the archive duplicate");
		CHECK(countAll(db, QStringLiteral("This message is OMEMO encrypted.")) == 0,
			"the archived OMEMO notice row is purged");
		CHECK(countAll(db, QStringLiteral("I got an OMEMO encrypted message from him")) == 1,
			"real text that mentions OMEMO is kept");
		db.close();
	}

	// --- identical texts sent a minute apart are separate messages
	{
		QFile::remove(path);
		StoreDatabase db;
		db.open(path);
		db.insertMessage(rec("first",10000,body,IMessageStore::EncOmemo));
		db.insertMessage(rec("second",10600,body,IMessageStore::EncOmemo));
		const Served s = served(db, body);
		CHECK(s.total == 2, "the same text re-sent a minute later is not collapsed");
		db.close();
	}

	QFile::remove(path);
	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
