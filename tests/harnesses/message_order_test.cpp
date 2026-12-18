// Checks the canonical Message comparator: same-second messages resolve by
// their XEP-0359 identities, and fully equal messages keep arrival order.
#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <algorithm>
#include <functional>
#include <cstdio>
#include "utils/message.h"
#include "definitions/messagedataroles.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static Message msg(const QString &AId, const QString &ABody, qint64 ATime = 1000)
{
	Message m;
	m.setId(AId);
	m.setBody(ABody);
	m.setDateTime(QDateTime::fromSecsSinceEpoch(ATime));
	return m;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const QDateTime t = QDateTime::fromSecsSinceEpoch(1000);

	CHECK(msg("b","B",1000) < msg("c","C",1000),"same second: id b < c");
	CHECK(!(msg("b","B",1000) < msg("a","A",1000)),"same second: b is not before a");
	CHECK(msg("a","A",900) < msg("z","Z",1000),"time dominates identity");
	CHECK(msg("", "aaa",1000) < msg("","bbb",1000),"no ids: body tie-break");
	CHECK(!(msg("x","same",1000) < msg("x","same",1000)),"identical messages compare equal");

	QList<Message> list;
	list << msg("b","B") << msg("a","A") << msg("c","C");
	std::stable_sort(list.begin(),list.end(),std::less<Message>());
	CHECK(list.at(0).id()=="a" && list.at(1).id()=="b" && list.at(2).id()=="c",
		"stable sort resolves same-second messages by id");

	// Two copies of one delivery with different message ids but one shared
	// XEP-0359 stanza-id must dedup and sort identically.
	Message a = msg("local-id","decrypted",1000);
	Message b = msg("archive-id","[OMEMO encrypted]",1000);
	QDomElement sid = b.stanza().addElement("stanza-id","urn:xmpp:sid:0");
	sid.setAttribute("id","shared-stanza-id");
	sid = a.stanza().addElement("stanza-id","urn:xmpp:sid:0");
	sid.setAttribute("id","shared-stanza-id");
	CHECK(a.stableIds().contains("shared-stanza-id") && b.stableIds().contains("shared-stanza-id"),
		"both copies expose the shared XEP-0359 identity");
	// The copies have different id sets, so the comparator orders them
	// deterministically; dedup (isSameMessage) is what merges them.
	const bool aBeforeB = a<b, bBeforeA = b<a;
	CHECK(aBeforeB!=bBeforeA,"copies of one delivery get a deterministic order");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
