#ifndef MUCHISTORYORDER_H
#define MUCHISTORYORDER_H

#include <QList>
#include <utils/message.h>

// The archive protocol hands every collection in one canonical ascending order
// (dateTime -> stableIds -> body). A MUC window renders history oldest-first,
// so it must not use the old descending assumptions: messages[0] is the oldest,
// the newest rows are the trailing duplicates of still-pending live messages,
// and the lower bound for the next request is the first row, not the last.
//
// The index maths lives here so the offscreen harness can check it without
// constructing a chat window (and its whole UI/roster dependency tree).
#define MUC_HISTORY_DUPLICATE_DELTA  (2*60)

struct MucHistoryPlan
{
	int duplicateTail;   // newest history rows that repeat pending messages
	int lastIndex;       // last index to render, -1 when there is nothing to show
	QList<int> render;   // indices in oldest-to-newest render order
};

static inline MucHistoryPlan mucHistoryPlan(const QList<Message> &AHistory, const QList<Message> &APending)
{
	MucHistoryPlan plan;
	// Both lists are chronological (append order): AHistory is the ascending
	// archive body, APending is the live messages with the newest one last.
	// Walk both from the newest end to find how many history rows the pending
	// set already shows.
	plan.duplicateTail = 0;
	while (plan.duplicateTail<AHistory.count() && plan.duplicateTail<APending.count())
	{
		const Message &history = AHistory.at(AHistory.count()-plan.duplicateTail-1);
		const Message &pending = APending.at(APending.count()-plan.duplicateTail-1);
		if (history.body()!=pending.body()
			|| qAbs(history.dateTime().secsTo(pending.dateTime()))>=MUC_HISTORY_DUPLICATE_DELTA)
			break;
		plan.duplicateTail++;
	}
	plan.lastIndex = AHistory.count()-plan.duplicateTail-1;
	for (int i=0; i<=plan.lastIndex; i++)
		plan.render.append(i);
	return plan;
}

#endif // MUCHISTORYORDER_H
