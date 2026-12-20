// Offscreen check of the edited pencil for store-resolved corrections:
// the store marks the visible row, the style options carry the flag, and
// messagecorrect contributes a pencil through the marks slot and cleans up
// its temporary locator afterwards.
#include <QApplication>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextBlock>
#include <QEventLoop>
#include <QTimer>
#include <cstdio>

#define private public
#define protected public
#include "messagecorrect.h"
#include "sqlmessagestore.h"
#undef protected
#undef private
#include <definitions/messagemarks.h>
#include <definitions/messagestylehandlerorders.h>
#include <definitions/messagedataroles.h>
#include <definitions/namespaces.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

static void pump()
{
	QEventLoop loop;
	QTimer::singleShot(0,&loop,&QEventLoop::quit);
	loop.exec();
}

int main(int argc, char **argv)
{
	QApplication app(argc,argv);

	// 1. The visible store row of a correction is marked as edited.
	{
		SqlMessageStore store;
		IMessageStoreRecord r;
		r.streamJid = Jid("me@xmp.org");
		r.contactJid = Jid("peer@xmp.org");
		r.directionIn = true;
		r.stanzaId = "edit-1";
		r.replacesStanzaId = "original";
		r.body = "edited text";
		r.serverTime = QDateTime::fromSecsSinceEpoch(1000);
		const Message m = store.recordToMessage(r);
		CHECK(m.data(MDR_MESSAGE_EDITED).toBool(),"corrected store row carries MDR_MESSAGE_EDITED");

		r.replacesStanzaId.clear();
		CHECK(!store.recordToMessage(r).data(MDR_MESSAGE_EDITED).toBool(),
			"plain store row is not marked as edited");
	}

	// 1b. The delivery/display state of a store row reaches the message roles.
	{
		SqlMessageStore store;
		IMessageStoreRecord r;
		r.streamJid = Jid("me@xmp.org");
		r.contactJid = Jid("peer@xmp.org");
		r.stanzaId = "marked-1";
		r.body = "marked text";
		r.receiptState = IMessageStore::ReceiptDelivered;
		r.displayedState = IMessageStore::Displayed;
		const Message m = store.recordToMessage(r);
		CHECK(m.data(MDR_MESSAGE_RECEIPT_STATE).toInt()==IMessageStore::ReceiptDelivered,
			"delivered row carries MDR_MESSAGE_RECEIPT_STATE");
		CHECK(m.data(MDR_MESSAGE_DISPLAYED_STATE).toInt()==IMessageStore::Displayed,
			"displayed row carries MDR_MESSAGE_DISPLAYED_STATE");
	}

	// 2. Options carry the flag (default off).
	IMessageStyleContentOptions options;
	CHECK(!options.edited,"edited flag defaults to false");
	CHECK(options.receiptState==0 && options.displayedState==0,"mark states default to none");
	options.edited = true;
	options.messageId = "edit-1";

	// 3. The marks slot contributes the pencil and the deferred pass cleans up.
	MessageCorrect correct;
	QTextBrowser browser;
	QString html = correct.messageStyleContentSlot(MSHO_MESSAGECORRECT,&browser,
		MSM_CONTENT_SLOT_MARKS,true,options);
	CHECK(html.contains("&#9998;"),"marks slot contributes the pencil glyph");
	QTextCursor cursor(browser.document());
	cursor.insertHtml("body"+html);
	CHECK(browser.document()->toPlainText().contains(QChar(0x270E)),"pencil lands in the document");
	pump();
	const QString text = browser.document()->toPlainText();
	CHECK(!text.contains(QChar(0x200D)),"temporary locator is removed after alignment");
	CHECK(text.count(QChar(0x270E))==1,"the pencil is inserted exactly once");
	CHECK(browser.document()->findBlock(0).blockFormat().tabPositions().isEmpty()==false,
		"right tab stop applied for the mark");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
