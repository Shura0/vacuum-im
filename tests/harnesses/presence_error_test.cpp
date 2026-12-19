// Offscreen check of Presence::onXmppStreamError: an intentional abort
// (xmppstream-destroyed) must produce Offline with no error text, while a
// real connection failure must still produce Error. The saved "active"
// account option is a separate mechanism and is not touched here.
#include <QCoreApplication>
#include <QDebug>
#include <cstdio>

#include "presence.h"
#include <definitions/internalerrors.h>
#include <definitions/namespaces.h>
#include <interfaces/istanzaprocessor.h>
#include <interfaces/ixmppstreammanager.h>
#include <utils/xmpperror.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

class FakeStream : public QObject, public IXmppStream
{
public:
	FakeStream() : QObject() {}
	QObject *instance() override { return this; }
	bool open() override { return true; }
	void close() override {}
	void abort(const XmppError &) override {}
	bool isOpen() const override { return false; }   // abort() already set SS_ERROR
	bool isConnected() const override { return false; }
	QString streamId() const override { return "fake"; }
	XmppError error() const override { return XmppError(); }
	Jid streamJid() const override { return Jid("me@xmp.org"); }
	void setStreamJid(const Jid &) override {}
	bool requestPassword() override { return false; }
	QString password() const override { return QString(); }
	void setPassword(const QString &) override {}
	QString defaultLang() const override { return "en"; }
	void setDefaultLang(const QString &) override {}
	bool isEncryptionRequired() const override { return false; }
	void setEncryptionRequired(bool) override {}
	IConnection *connection() const override { return NULL; }
	void setConnection(IConnection *) override {}
	bool isKeepAliveTimerActive() const override { return false; }
	void setKeepAliveTimerActive(bool) override {}
	qint64 sendStanza(Stanza &) override { return 0; }
	void insertXmppDataHandler(int, IXmppDataHandler *) override {}
	void removeXmppDataHandler(int, IXmppDataHandler *) override {}
	void insertXmppStanzaHandler(int, IXmppStanzaHadler *) override {}
	void removeXmppStanzaHandler(int, IXmppStanzaHadler *) override {}
protected:
	void opened() override {}
	void closed() override {}
	void aboutToClose() override {}
	void error(const XmppError &) override {}
	void jidAboutToBeChanged(const Jid &) override {}
	void jidChanged(const Jid &) override {}
	void passwordRequested(bool &) override {}
	void passwordProvided(const QString &) override {}
	void connectionChanged(IConnection *) override {}
	void dataHandlerInserted(int, IXmppDataHandler *) override {}
	void dataHandlerRemoved(int, IXmppDataHandler *) override {}
	void stanzaHandlerInserted(int, IXmppStanzaHadler *) override {}
	void stanzaHandlerRemoved(int, IXmppStanzaHadler *) override {}
	void streamDestroyed() override {}
};

class FakeProcessor : public IStanzaProcessor
{
public:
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
	void removeStanzaHandle(int) override {}
protected:
	void stanzaSent(const Jid &, const Stanza &) override {}
	void stanzaReceived(const Jid &, const Stanza &) override {}
	void stanzaHandleInserted(int, const IStanzaHandle &) override {}
	void stanzaHandleRemoved(int, const IStanzaHandle &) override {}
private:
	QObject FObject;
};

class TestPresence : public Presence
{
public:
	TestPresence(IXmppStream *AS, IStanzaProcessor *AP) : Presence(AS,AP) {}
	void fireError(const XmppError &AError) { onXmppStreamError(AError); }
};

static bool check(const XmppError &AError, int AExpectedShow, bool AExpectEmptyText)
{
	FakeStream stream;
	FakeProcessor processor;
	TestPresence presence(&stream,&processor);
	int show = -1;
	QString text;
	QObject::connect(&presence,&Presence::changed,[&](int AShow,const QString &AText,int){ show=AShow; text=AText; });
	presence.fireError(AError);
	return show==AExpectedShow && (AExpectEmptyText ? text.isEmpty() : !text.isEmpty());
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	XmppError::registerError(NS_INTERNAL_ERROR,IERR_XMPPSTREAM_DESTROYED,"XMPP stream destroyed");
	XmppError::registerError(NS_INTERNAL_ERROR,IERR_XMPPSTREAM_CLOSED_UNEXPECTEDLY,"Connection closed unexpectedly");

	CHECK(check(XmppError(IERR_XMPPSTREAM_DESTROYED),IPresence::Offline,true),
		"intentional abort -> Offline with no status text (no error popup)");
	CHECK(check(XmppError(IERR_XMPPSTREAM_CLOSED_UNEXPECTEDLY),IPresence::Error,false),
		"real connection failure -> Error with status text (popup kept)");
	CHECK(check(XmppError("some-real-failure"),IPresence::Error,false),
		"other internal error -> Error");
	CHECK(check(XmppError("not-authorized",QString(),NS_XMPP_SASL_ERROR),IPresence::Error,false),
		"SASL error -> Error");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
