// Exact regression from the live chat: two messages stamped in the same
// second whose id strings sort opposite to their arrival order.
#include <QCoreApplication>
#include <algorithm>
#include <functional>
#include <cstdio>
#include "utils/message.h"
#include "definitions/messagedataroles.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static Message msg(const QString &AId, const QString &ABody, qint64 ARow)
{
	Message m;
	m.setId(AId);
	m.setBody(ABody);
	m.setDateTime(QDateTime::fromSecsSinceEpoch(1000));
	if (ARow>0)
		m.setData(MDR_MESSAGE_STORE_ROW_ID,ARow);
	return m;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QString earlyId = "{a0042ca5-4bf3-4034-8e85-511f5169a469}"; // arrived first
	const QString lateId  = "c1fd5e2b50474adebdc771184595ebdc";       // arrived second

	CHECK(msg(earlyId,"r",5508).stableIds().first().startsWith("!row"),
		"row id is the first identity of a store row");
	CHECK(msg(earlyId,"r",5508) < msg(lateId,"reblog",5509),
		"equal-second store rows keep arrival order");
	CHECK(!(msg(lateId,"reblog",5509) < msg(earlyId,"r",5508)),"the reverse comparison is false");

	QList<Message> list;
	list << msg(lateId,"reblog",5509) << msg(earlyId,"r",5508);
	std::stable_sort(list.begin(),list.end(),std::less<Message>());
	CHECK(list.at(0).id()==earlyId && list.at(1).id()==lateId,
		"stable sort restores the original chat order");

	// Without a store row the old deterministic id tie-break still applies.
	CHECK(msg(lateId,"reblog",0) < msg(earlyId,"r",0),
		"non-store messages still resolve ties by id");

	// The pseudo identity must not hide a shared real identity (dedup).
	Message a = msg("origin","same body",1);
	Message b = msg("archive-copy","same body",2);
	b.setData(MDR_MESSAGE_ARCHIVE_ID,"origin");
	CHECK(a.stableIds().contains("origin") && b.stableIds().contains("origin"),
		"shared real id survives the row pseudo identity");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
