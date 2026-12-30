// Step 1 skeleton: the real MessageListModel + MessageItemDelegate, with one
// QTextDocument per message row. The delegates' renderer stands in for the
// style engine's renderMessageDocument() (the harness stays offscreen).
#include <QCoreApplication>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextBlock>
#include <cstdio>

#include <utils/messagelistmodel.h>
#include <utils/messageitemdelegate.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

// Two different messages whose old invisible locators would collide.
static QString fakeToken(const QString &AId)
{
	return AId==QLatin1String("a") || AId==QLatin1String("b") ? QLatin1String("same") : AId;
}

static QString rowHtml(const QString &ABody, bool ADelivered, bool ADisplayed,
	bool AEdited, bool AOmemo)
{
	QString html = QLatin1String("<p>")+ABody.toHtmlEscaped();
	if (ADelivered)
		html += QLatin1String(" <span class=\"receipt\">&#10004;</span>");
	if (ADisplayed)
		html += QLatin1String(" <span class=\"displayed\">&#10004;</span>");
	if (AEdited)
		html += QLatin1String(" <span class=\"edited\">&#9998;</span>");
	if (AOmemo)
	{
		const char32_t lock = 0x1F512;
		html += QLatin1String(" <span class=\"omemo\">")+QString::fromUcs4(&lock,1)+QLatin1String("</span>");
	}
	return html+QLatin1String("</p>");
}

static QTextDocument *renderRow(const QString &AHtml,
	const IMessageStyleContentOptions &, const IMessageStyleContentOptions *, int AWidth,
	int *ABodyStart, int *ABodyEnd)
{
	QTextDocument *doc = new QTextDocument;
	doc->setTextWidth(AWidth>0 ? AWidth : 400);
	QTextCursor cursor(doc);
	cursor.insertHtml(AHtml);
	if (ABodyStart && ABodyEnd)
	{
		*ABodyStart = 0;
		*ABodyEnd = qMax(0,doc->characterCount()-1);
	}
	return doc;
}

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);

	MessageListModel model;
	MessageItemDelegate delegate;
	delegate.setRenderer(renderRow);
	delegate.setDocumentWidth(400);
	delegate.attachModel(&model);

	IMessageStyleContentOptions opts;
	opts.kind = IMessageStyleContentOptions::KindMessage;
	opts.senderId = QLatin1String("peer@xmp.org");
	opts.time = QDateTime::fromSecsSinceEpoch(1000);

	model.appendMessage("a",rowHtml("first",true,false,false,false),opts);
	model.appendMessage("b",rowHtml("second",false,false,false,true),opts);

	CHECK(fakeToken("a")==fakeToken("b"),"old locators would collide for a and b");
	CHECK(model.rowCount()==2,"two message rows in the model");
	QTextDocument *docA = delegate.documentFor(model.index(0,0));
	QTextDocument *docB = delegate.documentFor(model.index(1,0));
	CHECK(docA!=nullptr && docB!=nullptr && docA!=docB,"each row owns its document");
	CHECK(delegate.documentFor(model.index(0,0))==docA,"delegate reuses the cached document");

	// A receipt for one colliding message must not touch the other one.
	model.replaceMessage("a",rowHtml("first",true,true,false,false),opts);
	docA = delegate.documentFor(model.index(0,0));
	CHECK(docA->toPlainText().count(QChar(0x2714))==2,
		"delivered and displayed checks land on message a");
	CHECK(!delegate.documentFor(model.index(1,0))->toPlainText().contains(QChar(0x2714)),
		"message b unaffected by a's checks");

	// The four regression shapes from the anchor approach.
	QTextBlock blockA = docA->findBlock(0);
	CHECK(blockA.isValid() && blockA.text().contains(QLatin1String("first"))
		&& blockA.text().contains(QChar(0x2714)),
		"checks share the message's line, not a stray separate line");
	CHECK(docA->toPlainText().count(QChar(0x2714))==2
		&& docA->toPlainText().count(QChar(0x270E))==0,
		"no tripled glyphs before a correction");

	// A correction re-renders the row from its store state: one visible row,
	// one pencil, original timestamp preserved by the model.
	IMessageStyleContentOptions editedOpts = opts;
	editedOpts.edited = true;
	model.replaceMessage("a",rowHtml("first edited",true,true,true,false),editedOpts);
	docA = delegate.documentFor(model.index(0,0));
	CHECK(model.rowCount()==2,"correction did not create a second row");
	CHECK(model.index(0,0).data(MessageListModel::OptionsRole)
		.value<IMessageStyleContentOptions>().time==opts.time,
		"correction kept the row's timestamp");
	CHECK(docA->toPlainText().startsWith(QLatin1String("first edited")),
		"correction replaces the row's body in place");
	CHECK(docA->toPlainText().count(QChar(0x270E))==1
		&& docA->toPlainText().count(QChar(0x2714))==2,
		"corrected row has exactly one pencil and two checks");

	// Non-BMP glyph stays a whole surrogate pair: no insertion between halves.
	const char32_t lockCode = 0x1F512;
	const QString lock = QString::fromUcs4(&lockCode,1);
	CHECK(delegate.documentFor(model.index(1,0))->toPlainText().contains(lock),
		"OMEMO lock is not split into missing-glyph halves");

	// Consecutive grouping is a model property, not a document position.
	IMessageStyleContentOptions nextOpts = opts;
	nextOpts.time = opts.time.addSecs(30);
	model.appendMessage("c",rowHtml("third",false,false,false,false),nextOpts);
	CHECK(model.index(2,0).data(MessageListModel::ConsecutiveRole).toBool(),
		"consecutive flag comes from neighbouring rows");
	nextOpts.senderId = QLatin1String("other@xmp.org");
	model.replaceMessage("c",rowHtml("third",false,false,false,false),nextOpts);
	CHECK(!model.index(2,0).data(MessageListModel::ConsecutiveRole).toBool(),
		"different sender breaks the consecutive group");

	// Trimming is row removal: the documents of removed rows go away, the
	// surviving (newest) row keeps its document and marks.
	QTextDocument *docC = delegate.documentFor(model.index(2,0));
	model.trimTo(1);
	CHECK(model.rowCount()==1,"trim removed the old rows");
	CHECK(model.idAt(0)==QLatin1String("c"),"trim kept the newest row");
	CHECK(delegate.documentFor(model.index(0,0))==docC,
		"remaining row keeps its document and marks");

	// Successive XEP-0308 corrections of one message all reference the
	// original id (Hermes streams several refinements of the same message).
	model.appendMessage(QLatin1String("orig"),rowHtml(QLatin1String("original"),false,false,false,false),opts);
	const int origRow = model.rowForId(QLatin1String("orig"));
	IMessageStyleContentOptions corr1 = opts;
	corr1.messageId = QLatin1String("corr-1");
	corr1.edited = true;
	model.replaceWithCorrection(QLatin1String("orig"),rowHtml(QLatin1String("correction 1"),false,false,true,false),corr1);
	CHECK(model.rowForId(QLatin1String("orig"))==origRow
		&& model.idAt(origRow)==QLatin1String("corr-1"),
		"first correction keeps the row findable by the original id");
	IMessageStyleContentOptions corr2 = opts;
	corr2.messageId = QLatin1String("corr-2");
	corr2.edited = true;
	model.replaceWithCorrection(QLatin1String("orig"),rowHtml(QLatin1String("correction 2"),false,false,true,false),corr2);
	CHECK(model.rowForId(QLatin1String("orig"))==origRow
		&& model.idAt(origRow)==QLatin1String("corr-2"),
		"second correction of the same original replaces the same row");
	CHECK(model.rowForId(QLatin1String("corr-1"))==origRow,
		"earlier correction id still resolves to the corrected row");
	CHECK(delegate.documentFor(model.index(origRow,0))->toPlainText().startsWith(QLatin1String("correction 2")),
		"chained correction re-renders the row body");

	// After a restart the store serves only the final row of each chain, with
	// the original id carried as an alias; a later live correction referencing
	// that original id must still update the same row.
	IMessageStyleContentOptions storeOpts = opts;
	storeOpts.messageId = QLatin1String("store-final");
	storeOpts.replacesMessageId = QLatin1String("store-orig");
	storeOpts.edited = true;
	model.appendMessage(storeOpts.messageId,rowHtml(QLatin1String("store final"),false,false,true,false),storeOpts);
	const int storeRow = model.rowForId(QLatin1String("store-final"));
	CHECK(storeRow>=0 && model.rowForId(QLatin1String("store-orig"))==storeRow,
		"store row keeps the original correction id as an alias");
	IMessageStyleContentOptions liveCorr = storeOpts;
	liveCorr.messageId = QLatin1String("store-new");
	liveCorr.replacesMessageId.clear();
	model.replaceWithCorrection(QLatin1String("store-orig"),rowHtml(QLatin1String("store new"),false,false,true,false),liveCorr);
	CHECK(model.idAt(storeRow)==QLatin1String("store-new"),
		"live correction after restart updates the store row");

	return failed;
}
