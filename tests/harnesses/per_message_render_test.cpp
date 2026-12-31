// Offscreen check of the per-row renderer: SimpleMessageStyle produces a
// standalone QTextDocument for one message using the same templates/CSS as
// the shared view, but without appending into that view's document.
#include <QApplication>
#include <QClipboard>
#include <QKeyEvent>
#include <QNetworkAccessManager>
#include <QTextDocument>
#include <QFile>
#include <cstdio>

#include "simplemessagestyle.h"
#include "messagelistview.h"
#include <interfaces/imessageliststyle.h>

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

int main(int argc, char **argv)
{
	QApplication app(argc,argv);
	const QString src = QString::fromLocal8Bit(qgetenv("VACUUM_SRC"));
	const QString stylePath = src+QLatin1String("/resources/simplemessagestyles/chat");
	CHECK(QFile::exists(stylePath+QLatin1String("/Info.plist")),"chat style files found");

	QWidget host;
	QNetworkAccessManager nam(&host);
	SimpleMessageStyle style(stylePath,&nam,&host);
	CHECK(style.isValid(),"chat style loaded");

	IMessageStyleOptions styleOptions;
	styleOptions.styleId = style.styleId();
	styleOptions.extended.insert(MSO_VARIANT,QLatin1String("Default"));

	IMessageStyleContentOptions opts;
	opts.kind = IMessageStyleContentOptions::KindMessage;
	opts.direction = IMessageStyleContentOptions::DirectionOut;
	opts.messageId = QLatin1String("m1");
	opts.senderId = QLatin1String("me@xmp.org");
	opts.senderName = QLatin1String("me");
	opts.time = QDateTime::fromSecsSinceEpoch(1000);

	QTextDocument *first = style.renderMessageDocument(QLatin1String("<p>hello row</p>"),
		opts,styleOptions.extended,nullptr,nullptr,400);
	CHECK(first!=nullptr,"per-row document created");
	CHECK(first->toPlainText().contains(QLatin1String("hello row")),"body rendered in its own document");
	CHECK(!first->toPlainText().contains(QLatin1String("%message%")),"content placeholders resolved");

	IMessageStyleContentOptions next = opts;
	next.time = opts.time.addSecs(20);
	next.messageId = QLatin1String("m2");
	QTextDocument *second = style.renderMessageDocument(QLatin1String("<p>second row</p>"),
		next,styleOptions.extended,&opts,nullptr,400);
	CHECK(second!=nullptr && second!=first,"each row gets a separate document");
	CHECK(second->toPlainText().contains(QLatin1String("second row")),"consecutive row rendered");
	CHECK(!first->toPlainText().contains(QLatin1String("second row")),"rows do not share content");

	delete first;
	delete second;

	// The opt-in view path: same style object also implements IMessageListStyle
	// and creates a QListView whose rows are rendered by renderMessageDocument.
	IMessageListStyle *listStyle = qobject_cast<IMessageListStyle *>(style.instance());
	CHECK(listStyle!=nullptr,"style exposes the optional list-view interface");
	if (listStyle!=nullptr)
	{
		QWidget *widget = listStyle->createMessageListWidget(styleOptions,&host);
		CHECK(qobject_cast<MessageListView *>(widget)!=nullptr,"list widget created");
		listStyle->appendMessageToList(widget,QLatin1String("<p>row one</p>"),opts);
		IMessageStyleContentOptions secondOpts = opts;
		secondOpts.messageId = QLatin1String("m2");
		listStyle->appendMessageToList(widget,QLatin1String("<p>row two</p>"),secondOpts);
		MessageListView *view = qobject_cast<MessageListView *>(widget);
		CHECK(view!=nullptr && view->messageModel()->rowCount()==2,"two rows appended to the list view");
		QTextDocument *rowDoc = view->messageDelegate()->documentFor(view->messageModel()->index(0,0),400);
		CHECK(rowDoc!=nullptr && rowDoc->toPlainText().contains(QLatin1String("row one")),
			"row document rendered through the style engine");
		listStyle->clearMessageList(widget);
		CHECK(view->messageModel()->rowCount()==0,"clear removes all rows");

		// Ctrl+C copies the body text of a character selection (mouse or Vim
		// visual selection share the same state; QListView has no copy action).
		listStyle->appendMessageToList(widget,QLatin1String("<p>select me</p>"),opts);
		int bodyStart = 0, bodyEnd = 0;
		const QString id = view->messageModel()->index(0,0).data(MessageListModel::IdRole).toString();
		CHECK(view->bodyRange(id,bodyStart,bodyEnd) && bodyEnd>bodyStart,
			"body range registered for the selected row");
		view->setVimSelection(0,bodyStart,0,bodyEnd,true);
		CHECK(view->selectedText().contains(QLatin1String("select me")),
			"visual selection yields the row body text");
		QApplication::clipboard()->clear();
		QKeyEvent copy(QEvent::KeyPress,Qt::Key_C,Qt::ControlModifier);
		QApplication::sendEvent(view,&copy);
		CHECK(copy.isAccepted(),"Ctrl+C accepted by the message list view");
		CHECK(QApplication::clipboard()->text().contains(QLatin1String("select me")),
			"Ctrl+C puts the selected body text on the clipboard");

		delete widget;
	}

	return failed;
}
