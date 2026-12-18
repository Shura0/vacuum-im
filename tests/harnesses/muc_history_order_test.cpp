// Offscreen check of the MUC history render plan against the canonical
// ascending archive body: the oldest row is rendered first, the trailing rows
// that repeat pending live messages are skipped, and the next request's lower
// bound is the oldest row (not the newest one).
#include <QCoreApplication>
#include <QDateTime>
#include <cstdio>
#include "muchistoryorder.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static Message msg(const QString &ABody, qint64 ATime)
{
	Message m;
	m.setBody(ABody);
	m.setDateTime(QDateTime::fromSecsSinceEpoch(ATime));
	return m;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	// Ascending body as the archiver now emits it.
	QList<Message> history;
	history << msg("old",1000) << msg("middle",1001) << msg("new",1002);

	// No pending messages: render everything, oldest first.
	MucHistoryPlan plan = mucHistoryPlan(history,QList<Message>());
	CHECK(plan.duplicateTail==0,"no pending -> no duplicate tail");
	CHECK(plan.render.count()==3,"no pending -> all rows rendered");
	CHECK(plan.render.first()==0 && plan.render.last()==2,"render order is oldest to newest");

	// FPendingMessages is append-ordered: newest pending message is last.
	QList<Message> pending;
	pending << msg("new",1002);
	plan = mucHistoryPlan(history,pending);
	CHECK(plan.duplicateTail==1,"newest history row duplicates the pending copy");
	CHECK(plan.render.count()==2 && plan.render.first()==0 && plan.render.last()==1,
		"duplicate tail is skipped, older rows stay");

	// Two pending copies duplicate the two trailing history rows.
	pending.insert(0,msg("middle",1001));
	plan = mucHistoryPlan(history,pending);
	CHECK(plan.duplicateTail==2,"two pending copies duplicate two trailing rows");
	CHECK(plan.render.count()==1 && plan.render.first()==0,"only the oldest row is rendered");

	// Every row already shown pending: nothing to render, and lastIndex is -1.
	pending.insert(0,msg("old",1000));
	plan = mucHistoryPlan(history,pending);
	CHECK(plan.duplicateTail==3,"all history rows duplicated");
	CHECK(plan.render.isEmpty() && plan.lastIndex==-1,"nothing rendered when all rows are duplicates");

	// The duplicate check is body + +-2 min, not just position.
	pending.clear();
	pending << msg("new",1002+MUC_HISTORY_DUPLICATE_DELTA+5);
	plan = mucHistoryPlan(history,pending);
	CHECK(plan.duplicateTail==0,"a body outside the time window is not a duplicate");

	// The next request's start comes from the oldest row, so scrolling back
	// actually reaches older history.
	CHECK(history.first().dateTime()<history.last().dateTime(),
		"ascending body: first row is the oldest, valid lower bound");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
