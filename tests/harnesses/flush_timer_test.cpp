// Regression check: the write timer must actually call flushWrites(), so a
// queued record reaches the DB without any read barrier. Before the fix the
// string-based connect printed "No such slot" and never fired.
#include <QCoreApplication>
#include <QEventLoop>
#include <QTimer>
#include <QFile>
#include <cstdio>

#define private public
#define protected public
#include "sqlmessagestore.h"
#undef protected
#undef private

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	qRegisterMetaType<IMessageStoreRecord>("IMessageStoreRecord");
	qRegisterMetaType<QList<IMessageStoreRecord>>("QList<IMessageStoreRecord>");

	const QString path = "/tmp/opencode/flush_timer_test.db";
	QFile::remove(path);

	SqlMessageStore store;
	CHECK(store.FStore->open(path),"store opens");
	QMetaObject::invokeMethod(store.FWriter,"open",Qt::BlockingQueuedConnection,Q_ARG(QString,path));

	IMessageStoreRecord r;
	r.streamJid = Jid("me@xmp.org");
	r.contactJid = Jid("peer@xmp.org");
	r.directionIn = true;
	r.stanzaId = "timer-row";
	r.body = "flushed by the timer";
	r.serverTime = QDateTime::fromSecsSinceEpoch(1000);
	r.localTime = r.serverTime;
	store.enqueueWrite(r);
	CHECK(store.FPendingWrites.count()==1,"record is queued");

	// No waitWrites(), no loadMessages(): only the 100 ms timer may flush.
	QEventLoop loop;
	QTimer::singleShot(500,&loop,&QEventLoop::quit);
	loop.exec();
	CHECK(store.FPendingWrites.isEmpty(),"the timer flushed the queue");

	StoreDatabase reader;
	CHECK(reader.open(path),"second connection opens the same WAL db");
	const QList<IMessageStoreRecord> rows = reader.loadMessages(Jid("me@xmp.org"),Jid("peer@xmp.org"),QDateTime(),100);
	CHECK(rows.count()==1,"record is visible without any read barrier");
	CHECK(!rows.isEmpty() && rows.first().body=="flushed by the timer","body committed");

	QMetaObject::invokeMethod(store.FWriter,"close",Qt::BlockingQueuedConnection);
	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
