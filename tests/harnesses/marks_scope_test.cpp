// Offscreen check of the per-message mark lookup: two messages whose
// invisible locators collide must still be patched independently. The
// helper in utils/messageviewrange.h restricts QTextDocument::find() to the
// region of the document registered for the owning message.
#include <QCoreApplication>
#include <QTextCursor>
#include <QTextDocument>
#include <cstdio>

#include <interfaces/imessagedocumentcontext.h>
#include <utils/messageviewrange.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

class MockContextManager : public IMessageDocumentContextManager
{
public:
	struct Marker { quint64 id; QTextCursor cursor; bool atStart; };
	struct Body { QTextCursor start; QTextCursor end; };

	QList<Marker> markers;
	QList<Body> bodies;
	quint64 nextId = 1;

	bool beginMessageContext(QTextDocument *ADocument, MessageDocumentContext &AContext) override
	{
		QTextCursor marker(ADocument);
		marker.movePosition(QTextCursor::End);
		const bool atStart = marker.position()==0;
		if (!atStart)
			marker.setPosition(marker.position()-1);
		AContext.document = ADocument;
		AContext.marker = marker;
		AContext.generation = 1;
		AContext.id = nextId++;
		AContext.atStart = atStart;
		markers.append({AContext.id,marker,atStart});
		return true;
	}
	bool isMessageContextValid(const MessageDocumentContext &AContext) const override
	{
		if (!AContext.document || AContext.id==0)
			return false;
		for (const Marker &m : markers)
			if (m.id==AContext.id)
				return true;
		return false;
	}
	int nextMessagePosition(const MessageDocumentContext &AContext) const override
	{
		for (int i=0; i<markers.count(); i++)
		{
			if (markers.at(i).id==AContext.id && i+1<markers.count())
				return markers.at(i+1).atStart ? 0 : markers.at(i+1).cursor.position()+1;
		}
		return -1;
	}
	void resetMessageContexts(QTextDocument *ADocument) override
	{
		for (int i=markers.count()-1; i>=0; i--)
			if (markers.at(i).cursor.document()==ADocument)
				markers.removeAt(i);
		for (int i=bodies.count()-1; i>=0; i--)
			if (bodies.at(i).start.document()==ADocument)
				bodies.removeAt(i);
		for (auto it=marks.begin(); it!=marks.end(); )
			if (it.value().document()==ADocument) it=marks.erase(it);
			else ++it;
	}
	void removeMessageContextsInRange(QTextDocument *ADocument, int APosition, int ALength) override
	{
		const int end = APosition+ALength;
		for (int i=markers.count()-1; i>=0; i--)
		{
			const int start = markers.at(i).atStart ? 0 : markers.at(i).cursor.position()+1;
			if (markers.at(i).cursor.document()==ADocument && start>=APosition && start<end)
				markers.removeAt(i);
		}
	}
	bool registerMessageBody(QTextDocument *ADocument, int AStart, int AEnd) override
	{
		QTextCursor start(ADocument), end(ADocument);
		start.setPosition(AStart);
		end.setPosition(AEnd);
		bodies.append({start,end});
		return true;
	}
	QList< QPair<int,int> > messageBodyRanges(QTextDocument *ADocument) const override
	{
		QList< QPair<int,int> > out;
		for (const Body &b : bodies)
			if (b.start.document()==ADocument)
				out.append(qMakePair(b.start.position(),b.end.position()));
		return out;
	}
	bool registerMessageMark(QTextDocument *ADocument, quint64 AContextId,
		const QString &AKey, int APosition) override
	{
		QTextCursor cursor(ADocument);
		cursor.setPosition(APosition);
		marks.insert(qMakePair(AContextId,AKey),cursor);
		return true;
	}
	QTextCursor messageMark(QTextDocument *ADocument, quint64 AContextId,
		const QString &AKey) const override
	{
		Q_UNUSED(ADocument);
		return marks.value(qMakePair(AContextId,AKey));
	}
	QHash< QPair<quint64,QString>, QTextCursor> marks;
};

static int appendMessage(QTextDocument *doc, MockContextManager &mgr,
	const QString &body, const QString &token, MessageDocumentContext &ctx)
{
	mgr.beginMessageContext(doc,ctx);
	const int start = ctx.atStart ? 0 : ctx.marker.position()+1;
	QTextCursor cursor(doc);
	cursor.movePosition(QTextCursor::End);
	cursor.insertText(body);
	const int bodyEnd = cursor.position();
	cursor.insertText(token);
	mgr.registerMessageBody(doc,start,bodyEnd);
	return bodyEnd;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);

	QTextDocument doc;
	MockContextManager mgr;
	// The same visible mark glyph for both messages: a document-wide find()
	// would always land on the first one. The anchor path binds each glyph to
	// its own message instead.
	const QString token = QStringLiteral("\u2714");

	MessageDocumentContext first, second;
	const int firstBodyEnd = appendMessage(&doc,mgr,"first body",token,first);
	const int secondBodyEnd = appendMessage(&doc,mgr,"second body",token,second);

	CHECK(firstBodyEnd < secondBodyEnd,"two messages appended in order");
	CHECK(doc.toPlainText().count(token)==2,"mark glyph appears twice in the document");

	QTextCursor found;
	CHECK(findMessageToken(&doc,&mgr,first,token,found),"first message token found");
	CHECK(found.selectionStart()==firstBodyEnd,"first lookup lands on first message");

	found = QTextCursor();
	CHECK(findMessageToken(&doc,&mgr,second,token,found),"second message token found");
	CHECK(found.selectionStart()==secondBodyEnd,"colliding lookup lands on second message");

	// Visible glyphs resolve to anchors bound to the owning message only.
	int firstAnchor = -1, secondAnchor = -1;
	CHECK(registerMarkAnchor(&doc,&mgr,first,QStringLiteral("receipt"),QStringLiteral("\u2714"),firstAnchor),
		"first glyph anchor registered");
	CHECK(registerMarkAnchor(&doc,&mgr,second,QStringLiteral("receipt"),QStringLiteral("\u2714"),secondAnchor),
		"colliding glyph anchor registered for the second message");
	CHECK(firstAnchor==firstBodyEnd && secondAnchor==secondBodyEnd,
		"two anchors with the same glyph stay in their own messages");
	CHECK(mgr.messageMark(&doc,first.id,QStringLiteral("receipt")).position()==firstBodyEnd,
		"first anchor cursor follows its message");
	CHECK(mgr.messageMark(&doc,second.id,QStringLiteral("receipt")).position()==secondBodyEnd,
		"second anchor cursor follows its message");

	// A context whose message was trimmed away must not match anything.
	mgr.resetMessageContexts(&doc);
	found = QTextCursor();
	CHECK(!findMessageToken(&doc,&mgr,second,token,found),"invalid context finds no token");

	// A message with no registered context must not trigger a document-wide
	// search even though the token exists twice in the document.
	found = QTextCursor();
	CHECK(!findMessageToken(&doc,&mgr,MessageDocumentContext(),token,found),
		"unregistered message finds no token");

	// Without a manager the old behaviour is preserved.
	found = QTextCursor();
	CHECK(findMessageToken(&doc,NULL,MessageDocumentContext(),token,found),"fallback lookup works");
	CHECK(found.selectionStart()==firstBodyEnd,"fallback uses whole-document find");

	return failed;
}
