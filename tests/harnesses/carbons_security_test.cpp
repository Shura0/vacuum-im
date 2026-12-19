// Offscreen check of XEP-0280 sender verification in MessageCarbons:
// a carbon must come from our own bare JID and its forwarded stanza must
// agree with the <sent>/<received> direction. Forged copies are consumed
// without ever reaching displayMessage/submitMessage.
#include <QCoreApplication>
#include <QDomDocument>
#include <QDebug>
#include <cstdio>

// Expose the private state used by stanzaReadWrite for test setup.
#define private public
#include "messagecarbons.h"
#undef private

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static Stanza carbon(bool ASent, const QString &AOuterFrom,
	const QString &AInnerFrom, const QString &AInnerTo,
	const QString &AType = QStringLiteral("chat"))
{
	const QString dir = ASent ? "sent" : "received";
	const QString from = AOuterFrom.isEmpty() ? QString() : QString(" from='%1'").arg(AOuterFrom);
	const QString xml = QString(
		"<message xmlns='jabber:client'%1 to='me@xmp.org/home' type='chat'>"
		  "<%2 xmlns='urn:xmpp:carbons:2'>"
		    "<forwarded xmlns='urn:xmpp:forward:0'>"
		      "<message xmlns='jabber:client' from='%3' to='%4' type='%5'><body>hi</body></message>"
		    "</forwarded>"
		  "</%2>"
		"</message>").arg(from,dir,AInnerFrom,AInnerTo,AType);
	QDomDocument doc;
	doc.setContent(xml,true);
	return Stanza(doc.documentElement());
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const Jid own("me@xmp.org/home");

	MessageCarbons carbons;
	carbons.FEnabled.insert(own,true);
	carbons.FSHIForwards.insert(own,1);

	int sent=0, received=0;
	QObject::connect(&carbons,&MessageCarbons::messageSent,[&](){ sent++; });
	QObject::connect(&carbons,&MessageCarbons::messageReceived,[&](){ received++; });

	Stanza w;
	bool accept=false, hooked=false;

#define FEED(st) do { accept=false; hooked=carbons.stanzaReadWrite(1,own,st,accept); } while(0)

	w=carbon(true,"me@xmp.org","me@xmp.org/phone","peer@xmp.org");       FEED(w);
	CHECK(accept && sent==1,"valid <sent> from own bare JID is accepted");
	w=carbon(false,"me@xmp.org","peer@xmp.org","me@xmp.org/phone");     FEED(w);
	CHECK(accept && received==1,"valid <received> from own bare JID is accepted");
	w=carbon(true,QString(),"me@xmp.org/phone","peer@xmp.org");         FEED(w);
	CHECK(accept && sent==2,"carbon without 'from' (from our server) is accepted");

	w=carbon(true,"attacker@evil.org","me@xmp.org/phone","peer@xmp.org"); FEED(w);
	CHECK(hooked && accept && sent==2,"forged <sent> from a foreign JID is consumed and dropped");
	w=carbon(false,"attacker@evil.org","peer@xmp.org","me@xmp.org/phone"); FEED(w);
	CHECK(hooked && accept && received==1,"forged <received> from a foreign JID is consumed and dropped");
	w=carbon(true,"me@xmp.org","peer@xmp.org","peer@xmp.org");           FEED(w);
	CHECK(sent==2,"<sent> forwarding someone else's message is dropped");
	w=carbon(false,"me@xmp.org","peer@xmp.org","peer@xmp.org");         FEED(w);
	CHECK(received==1,"<received> not addressed to us is dropped");

	// Groupchat carbons carry the room JID, not ours; the wrapper from check
	// still has to hold.
	w=carbon(true,"me@xmp.org","room@conf.example/nick","room@conf.example","groupchat"); FEED(w);
	CHECK(sent==3,"groupchat <sent> carbon with the room JID is accepted");
	w=carbon(false,"me@xmp.org","room@conf.example/nick","room@conf.example","groupchat"); FEED(w);
	CHECK(received==2,"groupchat <received> carbon with the room JID is accepted");
	w=carbon(true,"attacker@evil.org","room@conf.example/nick","room@conf.example","groupchat"); FEED(w);
	CHECK(sent==3,"groupchat carbon from a foreign wrapper is still dropped");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
