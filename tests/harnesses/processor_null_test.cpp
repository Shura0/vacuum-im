// Offscreen check: removing an active stream must not dereference a missing
// Notifications plugin. A stale notification id is planted on purpose so the
// old code would crash; the fixed code skips the lookup and still emits the
// stream-removed signal.
#include <QCoreApplication>
#include <cstdio>

#define private public
#include "messageprocessor.h"
#undef private
#include <interfaces/istanzaprocessor.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

class FakeProcessor : public IStanzaProcessor
{
public:
	int removed = 0;
	QObject *instance() override { return &FObject; }
	bool sendStanzaIn(const Jid &, Stanza &) override { return false; }
	bool sendStanzaOut(const Jid &, Stanza &) override { return false; }
	bool sendStanzaRequest(IStanzaRequestOwner *, const Jid &, Stanza &, int) override { return false; }
	Stanza makeReplyResult(const Stanza &) const override { return Stanza(); }
	Stanza makeReplyError(const Stanza &, const XmppStanzaError &) const override { return Stanza(); }
	bool checkStanza(const Stanza &, const QString &) const override { return false; }
	QList<int> stanzaHandles() const override { return QList<int>(); }
	IStanzaHandle stanzaHandle(int) const override { return IStanzaHandle(); }
	int insertStanzaHandle(const IStanzaHandle &) override { return 1; }
	void removeStanzaHandle(int) override { removed++; }
protected:
	void stanzaSent(const Jid &, const Stanza &) override {}
	void stanzaReceived(const Jid &, const Stanza &) override {}
	void stanzaHandleInserted(int, const IStanzaHandle &) override {}
	void stanzaHandleRemoved(int, const IStanzaHandle &) override {}
private:
	QObject FObject;
};

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const Jid own("me@xmp.org/home");

	MessageProcessor processor;
	FakeProcessor stanzas;
	processor.FStanzaProcessor = &stanzas;
	processor.FNotifications = NULL;                 // plugin disabled
	processor.FActiveStreams.insert(own,42);
	processor.FNotifyId2MessageId.insert(77,123);    // stale id: old code would crash here

	int removedSignals = 0;
	QObject::connect(&processor,&MessageProcessor::activeStreamRemoved,[&](){ removedSignals++; });
	processor.removeActiveStream(own);
	CHECK(stanzas.removed==1,"stanza handle is still removed");
	CHECK(removedSignals==1,"activeStreamRemoved is still emitted");
	CHECK(!processor.FActiveStreams.contains(own),"stream is removed from the active set");

	// The guarded helper itself must also survive a missing Notifications.
	processor.FNotifyId2MessageId.insert(99,456);
	int notifySignals = 0;
	QObject::connect(&processor,&MessageProcessor::messageNotifyRemoved,[&](){ notifySignals++; });
	processor.removeMessageNotify(456);
	CHECK(notifySignals==1,"removeMessageNotify still emits its signal");
	CHECK(!processor.FNotifyId2MessageId.contains(99),"stale notification mapping is cleaned up");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
