// Offscreen check that IArchiveHeader equality keeps per-thread collections
// distinct: the archiver uses headers.contains() when merging engine answers,
// so two threads sharing with/start must not collapse into one header.
#include <QCoreApplication>
#include <QMap>
#include <cstdio>
#include <interfaces/imessagearchiver.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static IArchiveHeader header(const QString &AThread, const QUuid &AEngine)
{
	IArchiveHeader h;
	h.with = Jid("peer@xmp.org");
	h.start = QDateTime::fromSecsSinceEpoch(1000);
	h.threadId = AThread;
	h.engineId = AEngine;
	return h;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QUuid a("11111111-1111-1111-1111-111111111111");
	const QUuid b("22222222-2222-2222-2222-222222222222");

	const IArchiveHeader t1 = header("thread-1",a);
	const IArchiveHeader t2 = header("thread-2",a);
	CHECK(t1!=t2,"different threads with the same with/start are distinct");
	QList<IArchiveHeader> headers;
	headers << t1 << t2;
	CHECK(headers.contains(t1) && headers.contains(t2),"both thread headers survive a merge");

	// Engines answering the same header should still collapse into one.
	CHECK(header("thread-1",a)==header("thread-1",b),
		"engine id stays out of header equality");
	// The archiver merges answers with QList::contains(), not QMap (which
	// orders by operator< and keeps the engines apart on purpose).
	QList<IArchiveHeader> engineHeaders;
	engineHeaders << t1;
	CHECK(engineHeaders.contains(header("thread-1",b)),
		"the same header from two engines still dedups in contains()");

	// operator< remains a strict order consistent with the distinct threads.
	CHECK((t1<t2) != (t2<t1),"different threads get a deterministic order");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
