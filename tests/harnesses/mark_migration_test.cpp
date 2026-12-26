// Offscreen check of the one-shot import of the old per-plugin JSON mark
// files into the v6 store columns. The import is forward-only and idempotent:
// running it twice, or feeding a lower state, never downgrades a row.
#include <QCoreApplication>
#include <QDomDocument>
#include <QFile>
#include <cstdio>
#include <utils/options.h>

#define private public
#define protected public
#include "sqlmessagestore.h"
#undef protected
#undef private

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static const Jid kStream("me@xmp.org");
static const Jid kPeer("peer@xmp.org");

static void writeState(const QString &APath, const QString &AJson)
{
	QFile file(APath);
	if (!file.open(QIODevice::WriteOnly))
	{ printf("FAIL  cannot write %s\n",qPrintable(APath)); failed++; return; }
	file.write(AJson.toUtf8());
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	qRegisterMetaType<IMessageStoreRecord>("IMessageStoreRecord");
	qRegisterMetaType<QList<IMessageStoreRecord> >("QList<IMessageStoreRecord>");

	const QString dir = QStringLiteral("/tmp/opencode");
	const QString db = dir+"/mark_migration_test.db";
	QFile::remove(db);
	writeState(dir+"/messagereceipts.state",
		QStringLiteral("{\"version\":1,\"messages\":[{\"id\":\"msg-1\",\"chat\":\"me@xmp.org\\npeer@xmp.org\",\"time\":1000,\"state\":1}]}"));
	writeState(dir+"/messagechatmarkers.state",
		QStringLiteral("{\"version\":1,\"messages\":[{\"id\":\"msg-1\",\"chat\":\"me@xmp.org\\npeer@xmp.org\",\"time\":1000,\"state\":1}]}"));

	QDomDocument optionsDoc;
	Options::setOptions(optionsDoc,dir,QByteArray());
	CHECK(Options::filesPath()==dir,"options point at the test profile");

	{
		StoreDatabase maker;
		CHECK(maker.open(db),"store opens to seed the row");
		IMessageStoreRecord r;
		r.streamJid = kStream;
		r.contactJid = kPeer;
		r.directionIn = false;
		r.stanzaId = QStringLiteral("msg-1");
		r.body = QStringLiteral("marked message");
		r.serverTime = QDateTime::fromSecsSinceEpoch(1000);
		r.localTime = r.serverTime;
		CHECK(maker.insertMessage(r)>0,"row stored before the migration");
		maker.close();
	}

	// Opening the plugin store fires the one-shot migration from readyChanged.
	{
		SqlMessageStore store;
		CHECK(store.FStore->open(db),"plugin store opens and runs the migration");
	}
	{
		StoreDatabase reader;
		reader.open(db);
		const IMessageStoreRecord row = reader.findMessage(kStream,kPeer,QStringLiteral("msg-1"));
		CHECK(row.receiptState==IMessageStore::ReceiptDelivered,"receipt state imported from JSON");
		CHECK(row.displayedState==IMessageStore::Displayed,"displayed state imported from JSON");
		reader.close();
	}

	// A second run with lower states must not undo the first one.
	writeState(dir+"/messagereceipts.state",
		QStringLiteral("{\"version\":1,\"messages\":[{\"id\":\"msg-1\",\"chat\":\"me@xmp.org\\npeer@xmp.org\",\"time\":1000,\"state\":0}]}"));
	{
		SqlMessageStore again;
		CHECK(again.FStore->open(db),"second plugin store opens and re-imports");
	}
	{
		StoreDatabase reader;
		reader.open(db);
		const IMessageStoreRecord row = reader.findMessage(kStream,kPeer,QStringLiteral("msg-1"));
		CHECK(row.receiptState==IMessageStore::ReceiptDelivered,"re-import is forward-only");
		reader.close();
	}

	QFile::remove(dir+"/messagereceipts.state");
	QFile::remove(dir+"/messagechatmarkers.state");
	QFile::remove(db);
	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
