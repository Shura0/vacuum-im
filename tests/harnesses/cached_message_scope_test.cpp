// Offscreen check of the contact-scoped OMEMO plaintext read-through: a bare
// stanza id is only unique per (account, contact), so an account-wide lookup
// must not hand another conversation's decrypted body to the recovery path.
#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <cstdio>
#include "storedatabase.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static IMessageStoreRecord rec(const QString &AContact, const QString &AId, const QString &ABody, qint64 ATime)
{
	IMessageStoreRecord r;
	r.streamJid = Jid("me@xmp.org");
	r.contactJid = Jid(AContact);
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
	const QString path = "/tmp/opencode/cached_scope_test.db";
	QFile::remove(path);
	StoreDatabase db;
	CHECK(db.open(path),"store opens");

	const Jid stream("me@xmp.org"), alice("alice@xmp.org"), bob("bob@xmp.org");
	QList<IMessageStoreRecord> batch;
	batch << rec("alice@xmp.org","shared-1","Alice plaintext",1000)
	      << rec("bob@xmp.org","shared-1","Bob plaintext",1001);
	CHECK(db.insertMessagesBatch(batch)==2,"two contacts stored the same stanza id");

	// The legacy account-wide lookup is still available (payload hashes use it),
	// and by design it returns the newest colliding row.
	CHECK(db.findMessage(stream,"shared-1").body=="Bob plaintext",
		"unscoped lookup returns the newest match");

	const IMessageStoreRecord a = db.findMessage(stream,alice,"shared-1");
	CHECK(a.rowId>0 && a.body=="Alice plaintext","scoped lookup finds Alice's row");
	const IMessageStoreRecord b = db.findMessage(stream,bob,"shared-1");
	CHECK(b.rowId>0 && b.body=="Bob plaintext","scoped lookup finds Bob's row");
	CHECK(db.findMessage(stream,Jid("carol@xmp.org"),"shared-1").rowId==0,
		"scoped lookup rejects an unknown contact");

	// The server id is scoped by the same predicate.
	IMessageStoreRecord withArchiveId = rec("alice@xmp.org","a-2","Archive body",1002);
	withArchiveId.serverId = "archive-2";
	CHECK(db.insertMessage(withArchiveId)>0,"archive-id row stored");
	CHECK(db.findMessage(stream,alice,"archive-2").body=="Archive body",
		"scoped archive-id lookup works");
	CHECK(db.findMessage(stream,bob,"archive-2").rowId==0,
		"scoped archive-id lookup is contact-restricted");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
