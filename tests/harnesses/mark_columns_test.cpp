// Offscreen check of the v6 store columns that own the delivery/display marks.
// A row is the source of truth: receipts and displayed markers update it by
// stanza id, states never downgrade, a displayed marker covers every earlier
// row of the same conversation, and an old v5 database migrates in place.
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
static const Jid kOther("other@xmp.org");

static IMessageStoreRecord rec(const QString &AId, qint64 ATime, const QString &ABody,
	const Jid &AContact = kPeer)
{
	IMessageStoreRecord r;
	r.streamJid = kStream;
	r.contactJid = AContact;
	r.directionIn = false;
	r.stanzaId = AId;
	r.body = ABody;
	r.serverTime = QDateTime::fromSecsSinceEpoch(ATime);
	r.localTime = r.serverTime;
	return r;
}

static IMessageStoreRecord byId(StoreDatabase &AStore, const QString &AId)
{
	return AStore.findMessage(kStream,kPeer,AId);
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QString path = "/tmp/opencode/mark_columns_test.db";
	QFile::remove(path);

	{
		StoreDatabase db;
		CHECK(db.open(path),"fresh store opens at schema v6");
		CHECK(db.insertMessage(rec("one",1000,"one"))>0,"first row stored");
		CHECK(db.insertMessage(rec("two",1001,"two"))>0,"second row stored");
		CHECK(db.insertMessage(rec("three",1002,"three"))>0,"third row stored");
		CHECK(db.insertMessage(rec("other",1001,"other",kOther))>0,"other conversation stored");

		const IMessageStoreRecord untouched = byId(db,"one");
		CHECK(untouched.receiptState==IMessageStore::ReceiptNone && untouched.displayedState==IMessageStore::DisplayNone,
			"new columns default to no marks");

		CHECK(db.setMessageReceipt(kStream,kPeer,"two",IMessageStore::ReceiptRequested,1002),
			"receipt requested updated the row");
		CHECK(db.setMessageReceipt(kStream,kPeer,"two",IMessageStore::ReceiptDelivered,1003),
			"delivered receipt updated the row");
		CHECK(!db.setMessageReceipt(kStream,kPeer,"two",IMessageStore::ReceiptRequested,1004),
			"a late request does not downgrade delivered");
		CHECK(!db.setMessageReceipt(kStream,kPeer,"missing",IMessageStore::ReceiptDelivered,1004),
			"unknown stanza id is refused");
		CHECK(byId(db,"two").receiptState==IMessageStore::ReceiptDelivered && byId(db,"two").receiptTime==1003,
			"the delivered state and time survive a round trip");

		CHECK(db.setMessageDisplayed(kStream,kPeer,"three",IMessageStore::Displayed,1004),
			"displayed marker updated the conversation");
		CHECK(byId(db,"one").displayedState==IMessageStore::Displayed
			&& byId(db,"two").displayedState==IMessageStore::Displayed
			&& byId(db,"three").displayedState==IMessageStore::Displayed,
			"a displayed marker covers all earlier rows of the chat");
		CHECK(!db.setMessageDisplayed(kStream,kPeer,"one",IMessageStore::DisplayMarkable,1005),
			"a markable note does not downgrade displayed");
		IMessageStoreRecord other;
		other = db.findMessage(kStream,kOther,"other");
		CHECK(other.displayedState==IMessageStore::DisplayNone,"the other conversation is untouched");

		// Equal seconds are ordered by row id (the chat's arrival order).
		CHECK(db.insertMessage(rec("burst-a",2000,"burst-a"))>0,"burst row a stored");
		CHECK(db.insertMessage(rec("burst-b",2000,"burst-b"))>0,"burst row b stored");
		CHECK(db.setMessageDisplayed(kStream,kPeer,"burst-a",IMessageStore::Displayed,2001),
			"displayed marker on the earlier burst row");
		CHECK(byId(db,"burst-b").displayedState==IMessageStore::DisplayNone,
			"a later row in the same second is not covered");

		// A re-delivery that knows the marks must upgrade the existing row.
		IMessageStoreRecord informed = rec("two",1001,"two");
		informed.receiptState = IMessageStore::ReceiptDelivered;
		informed.displayedState = IMessageStore::Displayed;
		informed.serverStanzaId = "sid-by-own-bare";
		CHECK(db.insertMessage(informed)==-1,"the informed re-delivery is a duplicate");
		CHECK(byId(db,"two").serverStanzaId==QStringLiteral("sid-by-own-bare"),
			"the re-delivery's server stanza id upgrades the row");

		// The read watermark: newest incoming markable row awaiting acknowledgement
		// and newest read row with a server stanza id for XEP-0490.
		IMessageStoreRecord incoming1 = rec("incoming-1",3000,"in-1");
		incoming1.directionIn = true;
		incoming1.displayedState = IMessageStore::DisplayMarkable;
		incoming1.serverStanzaId = QStringLiteral("sid-in-1");
		IMessageStoreRecord incoming2 = rec("incoming-2",3001,"in-2");
		incoming2.directionIn = true;
		incoming2.displayedState = IMessageStore::DisplayMarkable;
		incoming2.serverStanzaId = QStringLiteral("sid-in-2");
		CHECK(db.insertMessage(incoming1)>0 && db.insertMessage(incoming2)>0,"incoming markable rows stored");
		CHECK(db.pendingMarkerId(kStream,kPeer)==QStringLiteral("incoming-2"),
			"newest incoming markable row is the pending marker");
		CHECK(db.lastDisplayedStanzaId(kStream,kPeer).isEmpty(),"no read stanza id before acknowledgement");
		CHECK(db.setMessageDisplayed(kStream,kPeer,QStringLiteral("incoming-2"),IMessageStore::Displayed,3002),
			"pending marker acknowledged");
		CHECK(db.pendingMarkerId(kStream,kPeer).isEmpty(),"no pending marker left in the chat");
		CHECK(db.lastDisplayedStanzaId(kStream,kPeer)==QStringLiteral("sid-in-2"),
			"newest read stanza id is published by XEP-0490");
		db.close();
	}

	// A database written by the previous build: same schema minus the v6
	// columns, stamped v5. Reopening must add the columns transactionally.
	QFile::remove(path);
	{
		StoreDatabase maker;
		CHECK(maker.open(path),"build a store to copy the v5 schema from");
		maker.close();
	}
	{
		QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE","mark_columns_legacy");
		db.setDatabaseName(path);
		if (!db.open()) { printf("FAIL  legacy db open\n"); return 1; }
		bool renamed = true;
		{
			QSqlQuery q(db);
			// Recreate the table without the v6 columns by copying its schema
			// and dropping the five additions from the DDL.
			QString ddl;
			if (q.exec("SELECT sql FROM sqlite_master WHERE type='table' AND name='message'") && q.next())
				ddl = q.value(0).toString();
			const QStringList additions = {
				"receipt_state INTEGER NOT NULL DEFAULT 0", "receipt_time INTEGER NOT NULL DEFAULT 0",
				"displayed_state INTEGER NOT NULL DEFAULT 0", "displayed_time INTEGER NOT NULL DEFAULT 0",
				"server_stanza_id TEXT"
			};
			for (const QString &addition : additions)
				ddl.remove(", "+addition);
			if (ddl.isEmpty()) { printf("FAIL  no v5 ddl\n"); return 1; }
			renamed = q.exec("DROP TABLE message") && q.exec(ddl);
			if (renamed)
				renamed = q.exec("INSERT INTO message (account,contact,direction,server_time,local_time,body,stanza_id,encryption,source,hidden,added)"
					" VALUES ('me@xmp.org','peer@xmp.org',0,3000,3000,'legacy','legacy-id',1,0,0,3000)")
					&& q.exec("PRAGMA user_version=5");
			if (!renamed)
				printf("FAIL  legacy setup: %s\n",q.lastError().text().toUtf8().constData());
		}
		db.close();
		db = QSqlDatabase();
		QSqlDatabase::removeDatabase("mark_columns_legacy");
		if (!renamed)
			return 1;
	}
	{
		StoreDatabase db;
		CHECK(db.open(path),"v5 store opens after migration to v6");
		const IMessageStoreRecord legacy = byId(db,"legacy-id");
		CHECK(legacy.body==QStringLiteral("legacy") && legacy.encryption==IMessageStore::EncOmemo,
			"legacy row data survives the migration");
		CHECK(legacy.receiptState==IMessageStore::ReceiptNone && legacy.displayedState==IMessageStore::DisplayNone,
			"migrated row has empty marks");
		CHECK(db.setMessageReceipt(kStream,kPeer,"legacy-id",IMessageStore::ReceiptDelivered,3001),
			"the migrated row accepts a receipt");
		db.close();
		CHECK(db.open(path),"reopen after migration is clean");
		CHECK(byId(db,"legacy-id").receiptState==IMessageStore::ReceiptDelivered,"state survives reopen");
		db.close();
	}

	QFile::remove(path);
	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
