#include "messagelistview.h"
#include "simplemessagestyle.h"
#include <utils/logger.h>

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QFontMetrics>
#include <QPaintEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextLayout>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QClipboard>
#include <QScrollBar>
#include <QUrl>
#include <utils/options.h>
#include <definitions/optionvalues.h>

MessageListView::MessageListView(SimpleMessageStyle *AStyle,
	const IMessageStyleOptions &AOptions, QWidget *AParent) : QListView(AParent)
{
	FStyle = AStyle;
	FOptions = AOptions;
	FModel = new MessageListModel(this);
	FDelegate = new MessageItemDelegate(this);

	FDelegate->setRenderer([this](const QString &AHtml,
		const IMessageStyleContentOptions &AOptions,
		const IMessageStyleContentOptions *APrevious, int AWidth,
		int *ABodyStart, int *ABodyEnd) -> QTextDocument * {
			if (FStyle.isNull())
				return nullptr;
			return FStyle->renderMessageDocument(AHtml,AOptions,FOptions.extended,
				APrevious,this,AWidth,ABodyStart,ABodyEnd);
		});
	FDelegate->attachModel(FModel);

	setModel(FModel);
	setItemDelegate(FDelegate);
	setFrameShape(QFrame::NoFrame);
	setSelectionMode(QAbstractItemView::ExtendedSelection);
	setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
	setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	setUniformItemSizes(false);
	setSpacing(0);
	FDelegate->setDocumentWidth(viewport()->width());
	connect(&FVimFlashTimer,&QTimer::timeout,this,[this]() { viewport()->update(); });
}

void MessageListView::appendMessage(const QString &AHtml, const IMessageStyleContentOptions &AOptions)
{
	QString id = AOptions.messageId;
	if (id.isEmpty())
		id = QStringLiteral("row_%1").arg(FModel->rowCount()+1);
	FModel->appendMessage(id,AHtml,AOptions);
	const int maxMessages = Options::node(OPV_MESSAGES_MAXMESSAGESINWINDOW).value().toInt();
	if (maxMessages>0)
		FModel->trimTo(maxMessages);
	if (!AOptions.noScroll)
		scrollToBottom();
}

bool MessageListView::replaceMessage(const QString &AMessageId, const QString &AHtml,
	const IMessageStyleContentOptions &AOptions)
{
	const int row = FModel->rowForId(AMessageId);
	if (row<0)
		return false;
	FDelegate->invalidateMessage(AMessageId);
	// The row may currently be keyed by an earlier correction id.
	FDelegate->invalidateMessage(FModel->idAt(row));
	FModel->replaceWithCorrection(AMessageId,AHtml,AOptions);
	return true;
}

void MessageListView::clearMessages()
{
	FModel->clear();
}

QTextDocument *MessageListView::documentForMessage(const QString &AMessageId) const
{
	const int row = FModel->rowForId(AMessageId);
	if (row<0)
		return nullptr;
	return FDelegate->cachedDocument(AMessageId);
}

void MessageListView::replaceMessageContent(const QString &AMessageId, const QString &AHtml,
	const IMessageStyleContentOptions &AOptions)
{
	FModel->replaceMessage(AMessageId,AHtml,AOptions);
	scrollToBottom();
}

static bool docPositionAt(const QListView *AView, const MessageItemDelegate *ADelegate,
	const MessageListModel *AModel, const QPoint &APoint, int &ARow, int &ADocPos)
{
	const QModelIndex index = AView->indexAt(APoint);
	if (!index.isValid())
		return false;
	QTextDocument *doc = ADelegate->cachedDocument(
		index.data(MessageListModel::IdRole).toString());
	if (doc==nullptr)
		return false;
	const QRect rowRect = AView->visualRect(index);
	const QPointF docPoint = QPointF(APoint-rowRect.topLeft());
	ARow = index.row();
	ADocPos = 0;
	for (QTextBlock block=doc->begin(); block.isValid(); block=block.next())
	{
		QTextLayout *layout = block.layout();
		if (layout==nullptr)
			continue;
		const qreal blockY = doc->documentLayout()->blockBoundingRect(block).top();
		for (int i=0; i<layout->lineCount(); i++)
		{
			QTextLine line = layout->lineAt(i);
			const QRectF lineRect(line.x(),blockY+line.y(),line.width(),line.height());
			if (docPoint.y()<lineRect.top() || docPoint.y()>lineRect.bottom())
				continue;
			const qreal blockLeft = doc->documentLayout()->blockBoundingRect(block).left();
			ADocPos = block.position()+line.xToCursor(docPoint.x()-blockLeft-line.x());
			return true;
		}
	}
	ADocPos = docPoint.y()<0 ? 0 : qMax(0,doc->characterCount()-1);
	return true;
}

bool MessageListView::documentPositionAt(const QPoint &AViewportPos, int &ARow, int &ADocPos) const
{
	return ::docPositionAt(this,FDelegate,FModel,AViewportPos,ARow,ADocPos);
}

void MessageListView::mousePressEvent(QMouseEvent *AEvent)
{
	QListView::mousePressEvent(AEvent);
	if (AEvent->button()!=Qt::LeftButton)
		return;

	const QModelIndex index = indexAt(AEvent->pos());
	if (!index.isValid())
		return;
	const QString id = index.data(MessageListModel::IdRole).toString();
	QTextDocument *doc = FDelegate->cachedDocument(id);
	if (doc==nullptr || doc->documentLayout()==nullptr)
		return;

	// The row document is painted at the item's rect: translate the click
	// into document coordinates and resolve the anchor under it, exactly as
	// QTextBrowser does for a mouse click.
	const QPointF docPos = QPointF(AEvent->pos()-visualRect(index).topLeft());
	const QString href = doc->documentLayout()->anchorAt(docPos);
	if (!href.isEmpty())
	{
		emit messageUrlClicked(QUrl(href.trimmed()));
		return;
	}

	// Character-level mouse drag selection across row documents.
	FMouseDragging = true;
	FMouseAnchorRow = -1;
	FMouseAnchorPos = 0;
	docPositionAt(this,FDelegate,FModel,AEvent->pos(),FMouseAnchorRow,FMouseAnchorPos);
	FVimSelRowA = FMouseAnchorRow;
	FVimSelPosA = FMouseAnchorPos;
	FVimSelRowB = FMouseAnchorRow;
	FVimSelPosB = FMouseAnchorPos;
	FVimSelActive = false;
	FVimVisualLine = false;
	viewport()->update();
}

void MessageListView::mouseMoveEvent(QMouseEvent *AEvent)
{
	QListView::mouseMoveEvent(AEvent);
	if (!FMouseDragging || !(AEvent->buttons() & Qt::LeftButton) || FMouseAnchorRow<0)
		return;
	int row = -1, pos = 0;
	if (!docPositionAt(this,FDelegate,FModel,AEvent->pos(),row,pos))
		return;
	FVimSelRowA = FMouseAnchorRow;
	FVimSelPosA = FMouseAnchorPos;
	FVimSelRowB = row;
	FVimSelPosB = pos;
	FVimSelActive = true;
	viewport()->update();
}

void MessageListView::mouseReleaseEvent(QMouseEvent *AEvent)
{
	QListView::mouseReleaseEvent(AEvent);
	FMouseDragging = false;
}

void MessageListView::keyPressEvent(QKeyEvent *AEvent)
{
	if (AEvent->matches(QKeySequence::Copy))
	{
		// QListView has no native copy action; the classic QTextBrowser view
		// handled Ctrl+C itself. Copy the body text of the current mouse or
		// visual selection, never the sender/time/marks.
		const QString text = selectedText();
		if (!text.isEmpty())
		{
			QApplication::clipboard()->setText(text);
			QApplication::clipboard()->setText(text,QClipboard::Selection);
		}
		AEvent->accept();
		return;
	}
	QListView::keyPressEvent(AEvent);
}

QString MessageListView::selectedText() const
{
	if (!FVimSelActive || FVimSelRowA<0 || FVimSelRowB<0)
		return QString();
	int firstRow = FVimSelRowA, lastRow = FVimSelRowB;
	int firstPos = FVimSelPosA, lastPos = FVimSelPosB;
	if (lastRow<firstRow || (lastRow==firstRow && lastPos<firstPos))
	{
		qSwap(firstRow,lastRow);
		qSwap(firstPos,lastPos);
	}
	QString result;
	for (int row=firstRow; row<=lastRow && row<FModel->rowCount(); row++)
	{
		QTextDocument *doc = FDelegate->cachedDocument(
			FModel->index(row,0).data(MessageListModel::IdRole).toString());
		if (doc==nullptr)
			continue;
		const QString id = FModel->index(row,0).data(MessageListModel::IdRole).toString();
		int bodyStart = 0, bodyEnd = 0;
		if (bodyRange(id,bodyStart,bodyEnd))
		{
			// Only the message body is copyable, never sender/time/marks.
			const int from = row==firstRow ? qBound(bodyStart,firstPos,bodyEnd) : bodyStart;
			const int to = row==lastRow ? qBound(bodyStart,lastPos,bodyEnd) : bodyEnd;
			if (to<=from)
				continue;
			QTextCursor cursor(doc);
			cursor.setPosition(from);
			cursor.setPosition(to,QTextCursor::KeepAnchor);
			QString part = cursor.selectedText();
			part.replace(QChar(0x2029),QLatin1Char('\n'));
			result += part;
			if (row<lastRow && !result.endsWith(QLatin1Char('\n')))
				result += QLatin1Char('\n');
			continue;
		}
		const int lastChar = qMax(0,doc->characterCount()-1);
		const int from = row==firstRow ? qMin(firstPos,lastChar) : 0;
		const int to = row==lastRow ? qMin(lastPos,lastChar) : lastChar;
		QTextCursor cursor(doc);
		cursor.setPosition(from);
		cursor.setPosition(to,QTextCursor::KeepAnchor);
		QString part = cursor.selectedText();
		part.replace(QChar(0x2029),QLatin1Char('\n'));
		result += part;
		if (row<lastRow && !result.endsWith(QLatin1Char('\n')))
			result += QLatin1Char('\n');
	}
	return result;
}

void MessageListView::wheelEvent(QWheelEvent *AEvent)
{
	if (AEvent->angleDelta().y()==0)
	{
		QListView::wheelEvent(AEvent);
		return;
	}
	// QAbstractScrollArea's ScrollPerPixel wheel step multiplies the raw 120
	// delta by wheelScrollLines, which scrolls several messages per notch.
	// Scroll by a fixed number of text lines, like the classic text view.
	const int lines = qMax(1,QApplication::wheelScrollLines());
	const int lineHeight = qMax(12,QFontMetrics(font()).height());
	FWheelRemainder += qAbs(AEvent->angleDelta().y())/120.0*lines*lineHeight;
	const int step = qFloor(FWheelRemainder);
	FWheelRemainder -= step;
	if (step>0)
	{
		QScrollBar *scroll = verticalScrollBar();
		scroll->setValue(scroll->value()+(AEvent->angleDelta().y()>0 ? -step : step));
	}
	AEvent->accept();
}

void MessageListView::resizeEvent(QResizeEvent *AEvent)
{
	const bool changed = viewport()->width()>0
		&& qAbs(FDelegate->documentWidth()-viewport()->width())>2;
	if (changed)
		FDelegate->setDocumentWidth(viewport()->width());
	QListView::resizeEvent(AEvent);
	if (changed)
		doItemsLayout();
}

void MessageListView::setStyleOptions(const IMessageStyleOptions &AOptions)
{
	if (FOptions.styleId==AOptions.styleId && FOptions.extended==AOptions.extended)
		return;
	FOptions = AOptions;
	FDelegate->invalidateAll();
	doItemsLayout();
}

void MessageListView::setVimCursor(int ARow, int ADocPos, bool AVisible)
{
	if (FVimRow==ARow && FVimDocPos==ADocPos && FVimCursorVisible==AVisible)
		return;
	FVimRow = ARow;
	FVimDocPos = ADocPos;
	FVimCursorVisible = AVisible;
	viewport()->update();
}

void MessageListView::setVimSelection(int ARowA, int ADocPosA, int ARowB, int ADocPosB, bool AActive)
{
	if (FVimSelRowA==ARowA && FVimSelPosA==ADocPosA && FVimSelRowB==ARowB
		&& FVimSelPosB==ADocPosB && FVimSelActive==AActive)
		return;
	FVimSelRowA = ARowA;
	FVimSelPosA = ADocPosA;
	FVimSelRowB = ARowB;
	FVimSelPosB = ADocPosB;
	FVimSelActive = AActive;
	viewport()->update();
}

void MessageListView::setVimVisualLine(bool ALinewise)
{
	if (FVimVisualLine==ALinewise)
		return;
	FVimVisualLine = ALinewise;
	viewport()->update();
}

void MessageListView::setVimSearchMatch(int ARow, int ADocPos, int ALength)
{
	if (FVimSearchRow==ARow && FVimSearchPos==ADocPos && FVimSearchLen==ALength)
		return;
	FVimSearchRow = ARow;
	FVimSearchPos = ADocPos;
	FVimSearchLen = ALength;
	viewport()->update();
}

void MessageListView::flashVimRange(int ARow, int ADocPosA, int ADocPosB)
{
	FVimFlashRow = ARow;
	FVimFlashFrom = ADocPosA;
	FVimFlashTo = ADocPosB;
	FVimFlashTimer.setSingleShot(true);
	FVimFlashTimer.start(300);
	viewport()->update();
}

void MessageListView::paintEvent(QPaintEvent *AEvent)
{
	// The view may be shown with the default 100px viewport before its first
	// layout pass; sync the row document width to the real viewport here and
	// relayout so sizeHint() and paint() agree.
	const int width = viewport()->width();
	if (width>0 && qAbs(FDelegate->documentWidth()-width)>2)
	{
		FDelegate->setDocumentWidth(width);
		doItemsLayout();
	}
	QListView::paintEvent(AEvent);
	QPainter painter(viewport());

	auto paintRange = [this,&painter](int ARow, int AFrom, int ATo, const QColor &AColor) {
		if (ARow<0 || ARow>=FModel->rowCount() || ATo<=AFrom)
			return;
		const QModelIndex index = FModel->index(ARow,0);
		QTextDocument *doc = FDelegate->cachedDocument(
			index.data(MessageListModel::IdRole).toString());
		if (doc==nullptr || doc->documentLayout()==nullptr)
			return;
		const int lastChar = qMax(0,doc->characterCount()-1);
		const int from = qMin(AFrom,lastChar);
		const int to = qMin(ATo,lastChar);
		const QRect rowRect = visualRect(index);
		for (QTextBlock block=doc->findBlock(from); block.isValid() && block.position()<to; block=block.next())
		{
			QTextLayout *layout = block.layout();
			if (layout==nullptr)
				continue;
			const int bStart = qMax(from,block.position());
			const int bEnd = qMin(to,block.position()+block.length()-1);
			if (bEnd<=bStart)
				continue;
			const QRectF blockRect = doc->documentLayout()->blockBoundingRect(block);
			const qreal blockY = blockRect.top();
			const qreal blockLeft = blockRect.left();
			for (int i=0; i<layout->lineCount(); i++)
			{
				QTextLine line = layout->lineAt(i);
				const int lineStart = block.position()+line.textStart();
				const int lineEnd = lineStart+line.textLength();
				const int s = qMax(bStart,lineStart);
				const int e = qMin(bEnd,lineEnd);
				if (e<=s)
					continue;
				const qreal x1 = blockLeft+line.x()+line.cursorToX(s-block.position());
				const qreal x2 = blockLeft+line.x()+line.cursorToX(e-block.position());
				QRectF rect(rowRect.left()+x1,rowRect.top()+blockY+line.y(),x2-x1,line.height());
				rect &= QRectF(rowRect);
				painter.fillRect(rect,AColor);
			}
		}
	};

	if (FVimSelActive && FVimSelRowA>=0 && FVimSelRowB>=0)
	{
		int firstRow = FVimSelRowA, lastRow = FVimSelRowB;
		int firstPos = FVimSelPosA, lastPos = FVimSelPosB;
		if (lastRow<firstRow || (lastRow==firstRow && lastPos<firstPos))
		{
			qSwap(firstRow,lastRow);
			qSwap(firstPos,lastPos);
		}
		for (int row=firstRow; row<=lastRow && row<FModel->rowCount(); row++)
		{
			if (FVimVisualLine)
			{
				painter.fillRect(visualRect(FModel->index(row,0)),QColor(0xdc,0xdc,0xdc));
				continue;
			}
			QTextDocument *doc = FDelegate->cachedDocument(
				FModel->index(row,0).data(MessageListModel::IdRole).toString());
			const int lastChar = doc!=nullptr ? qMax(0,doc->characterCount()-1) : 0;
			const int from = row==firstRow ? qMin(firstPos,lastChar) : 0;
			const int to = row==lastRow ? qMin(lastPos,lastChar) : lastChar;
			paintRange(row,from,to,QColor(0x88,0x88,0x88,0x99));
		}
	}

	if (FVimSearchRow>=0 && FVimSearchLen>0)
		paintRange(FVimSearchRow,FVimSearchPos,FVimSearchPos+FVimSearchLen,QColor(0x40,0xc0,0x40,0x80));

	if (FVimFlashTimer.isActive() && FVimFlashRow>=0)
		paintRange(FVimFlashRow,FVimFlashFrom,FVimFlashTo,QColor(0x64,0x82,0xff,0x66));

	if (!FVimCursorVisible || FVimRow<0 || FVimRow>=FModel->rowCount())
		return;

	const QModelIndex index = FModel->index(FVimRow,0);
	QTextDocument *doc = FDelegate->cachedDocument(
		index.data(MessageListModel::IdRole).toString());
	if (doc==nullptr || doc->documentLayout()==nullptr)
		return;

	QTextCursor cursor(doc);
	cursor.setPosition(qMin(FVimDocPos,qMax(0,doc->characterCount()-1)));
	QTextBlock block = cursor.block();
	QTextLayout *layout = block.layout();
	if (layout==nullptr)
		return;
	const int posInBlock = cursor.positionInBlock();
	QTextLine line = layout->lineForTextPosition(posInBlock);
	if (!line.isValid())
		return;

	const QRect rowRect = visualRect(index);
	const QRectF blockRect = doc->documentLayout()->blockBoundingRect(block);
	const qreal docY = blockRect.top()+line.y();
	const qreal docX = blockRect.left()+line.x()+line.cursorToX(posInBlock);
	QRectF charRect = QRectF(rowRect.left()+docX,rowRect.top()+docY,9,line.height());
	charRect &= QRectF(rowRect);

	painter.fillRect(charRect,QColor(0x64,0x82,0xFF,0x99));
}

bool MessageListView::updateMessageMarks(const QString &AMessageId, int AReceiptState, int ADisplayedState)
{
	if (FModel->rowForId(AMessageId)<0)
		return false;
	FModel->updateMessageMarks(AMessageId,AReceiptState,ADisplayedState);
	return true;
}

bool MessageListView::bodyRange(const QString &AMessageId, int &AStart, int &AEnd) const
{
	return FDelegate->bodyRange(AMessageId,AStart,AEnd);
}

bool MessageListView::scrollToMessage(const QString &AMessageId)
{
	const int row = FModel->rowForId(AMessageId);
	if (row<0)
		return false;
	const QModelIndex index = FModel->index(row,0);
	if (!index.isValid())
		return false;
	scrollTo(index,QAbstractItemView::PositionAtTop);
	return true;
}

bool MessageListView::refreshMessage(const QString &AMessageId)
{
	const int row = FModel->rowForId(AMessageId);
	if (row<0)
		return false;
	const QModelIndex index = FModel->index(row,0);
	// replaceMessage bumps the revision, so the delegate drops this row's
	// document and the next paint renders it from the updated store state.
	FModel->replaceMessage(AMessageId,
		index.data(MessageListModel::HtmlRole).toString(),
		index.data(MessageListModel::OptionsRole).value<IMessageStyleContentOptions>());
	return true;
}

MessageListModel *MessageListView::messageModel() const
{
	return FModel;
}

MessageItemDelegate *MessageListView::messageDelegate() const
{
	return FDelegate;
}
