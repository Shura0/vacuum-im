// Offscreen check of the SQL store writer thread: open, queued writeBatch,
// blocking drain barrier, data visible to a second connection, clean shutdown.
#include <QCoreApplication>
#include <QThread>
#include <QDateTime>
#include <QFile>
#include <QMetaObject>
#include <QDebug>
#include <cstdio>

#include "storedatabase.h"
#include "storewriter.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static IMessageStoreRecord makeRec(const QString &AId, const QString &ABody, qint64 ATime,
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
	const QString path = "/tmp/opencode/store_writer_test.db";
	QFile::remove(path);
	printf("GUI thread: %p\n",(void *)QThread::currentThread());

	QThread thread;
	StoreWriter *writer = new StoreWriter;
	writer->moveToThread(&thread);
	thread.start();
	QMetaObject::invokeMethod(writer,"open",Qt::BlockingQueuedConnection,Q_ARG(QString,path));

	QList<IMessageStoreRecord> batch;
	batch << makeRec("root","original",1000)
	      << makeRec("e1","edit one",1004,"root")
	      << makeRec("e2","edit two",1008,"root");
	QMetaObject::invokeMethod(writer,"writeBatch",Qt::QueuedConnection,
		Q_ARG(QList<IMessageStoreRecord>,batch));
	QMetaObject::invokeMethod(writer,"drain",Qt::BlockingQueuedConnection);
	CHECK(thread.isRunning(),"writer thread alive after drain");

	// A separate GUI-side connection must see the committed rows.
	StoreDatabase reader;
	CHECK(reader.open(path),"second connection opens the same WAL database");
	const QList<IMessageStoreRecord> visible = reader.loadMessages(Jid("me@xmp.org"),Jid("peer@xmp.org"),QDateTime(),100);
	CHECK(visible.count()==1,"only the newest correction is visible");
	CHECK(!visible.isEmpty() && visible.first().body=="edit two","newest edit body");

	QMetaObject::invokeMethod(writer,"close",Qt::BlockingQueuedConnection);
	thread.quit();
	thread.wait();
	delete writer;
	CHECK(!thread.isRunning(),"writer thread stopped cleanly");
	CHECK(reader.open(path),"database still readable after writer close");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
