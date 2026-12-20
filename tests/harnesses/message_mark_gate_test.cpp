// Offscreen check of the shared 1:1 eligibility gate used by both mark
// plugins, so a carbon or an own-account mirror is never marked twice.
#include <QCoreApplication>
#include <cstdio>
#include <utils/messagemarkgate.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static const Jid kStream("me@xmp.org");

static Message chatMessage(const Jid &APeer)
{
	Message m;
	m.setType(Message::Chat);
	m.setFrom(APeer.full());
	m.setTo(kStream.full());
	m.setBody("hello");
	return m;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const Jid peer("peer@xmp.org");

	Message plain = chatMessage(peer);
	CHECK(isOneToOneMarkEligible(kStream,plain,true),"ordinary 1:1 chat message is eligible");

	Message outgoing = chatMessage(kStream);
	outgoing.setFrom(kStream.full());
	outgoing.setTo(peer.full());
	CHECK(isOneToOneMarkEligible(kStream,outgoing,false),"outgoing 1:1 chat message is eligible");

	Message group = chatMessage(peer);
	group.setType(Message::GroupChat);
	CHECK(!isOneToOneMarkEligible(kStream,group,true),"groupchat is not eligible");

	Message empty = chatMessage(peer);
	empty.setBody(QString());
	CHECK(!isOneToOneMarkEligible(kStream,empty,true),"bodyless message is not eligible");

	Message carbon = chatMessage(peer);
	carbon.stanza().addElement("sent",NS_MESSAGE_CARBONS);
	CHECK(!isOneToOneMarkEligible(kStream,carbon,true),"carbon copy is not eligible");

	Message own = chatMessage(Jid("me@xmp.org/phone"));
	CHECK(!isOneToOneMarkEligible(kStream,own,true),"own account mirror is not eligible");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
