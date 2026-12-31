#ifndef MESSAGELISTVIEW_H
#define MESSAGELISTVIEW_H

#include <QListView>
#include <QPointer>
#include <QResizeEvent>
#include <QTimer>
#include <interfaces/imessagestylemanager.h>
#include <interfaces/imessageviewdocumentprovider.h>
#include <utils/messagelistmodel.h>
#include <utils/messageitemdelegate.h>

class SimpleMessageStyle;

// Experimental chat view: one model row per message, one QTextDocument per
// row. The style engine renders the row through renderMessageDocument(), so
// corrections replace a row instead of moving text in a shared document.
class MessageListView : public QListView,
	public IMessageViewDocumentProvider
{
	Q_OBJECT
	Q_INTERFACES(IMessageViewDocumentProvider);
public:
	MessageListView(SimpleMessageStyle *AStyle, const IMessageStyleOptions &AOptions, QWidget *AParent);

	void appendMessage(const QString &AHtml, const IMessageStyleContentOptions &AOptions);
	bool replaceMessage(const QString &AMessageId, const QString &AHtml,
		const IMessageStyleContentOptions &AOptions);
	void clearMessages();
	void setStyleOptions(const IMessageStyleOptions &AOptions);
	//IMessageViewDocumentProvider
	QTextDocument *documentForMessage(const QString &AMessageId) const;
	void replaceMessageContent(const QString &AMessageId, const QString &AHtml,
		const IMessageStyleContentOptions &AOptions);
	bool scrollToMessage(const QString &AMessageId);
	bool refreshMessage(const QString &AMessageId);
	bool updateMessageMarks(const QString &AMessageId, int AReceiptState, int ADisplayedState);
	bool bodyRange(const QString &AMessageId, int &AStart, int &AEnd) const;
	MessageListModel *messageModel() const;
	MessageItemDelegate *messageDelegate() const;
	// Vim block cursor drawn over the current row (NORMAL hides it).
	Q_INVOKABLE void setVimCursor(int ARow, int ADocPos, bool AVisible);
	Q_INVOKABLE void setVimSelection(int ARowA, int ADocPosA, int ARowB, int ADocPosB, bool AActive);
	Q_INVOKABLE void setVimVisualLine(bool ALinewise);
	Q_INVOKABLE void setVimSearchMatch(int ARow, int ADocPos, int ALength);
	Q_INVOKABLE void flashVimRange(int ARow, int ADocPosA, int ADocPosB);
	// Character-level mouse selection inside the row documents.
	QString selectedText() const;
	// Maps a viewport point to a row's document character position.
	bool documentPositionAt(const QPoint &AViewportPos, int &ARow, int &ADocPos) const;
protected:
	void mousePressEvent(QMouseEvent *AEvent) override;
	void mouseMoveEvent(QMouseEvent *AEvent) override;
	void mouseReleaseEvent(QMouseEvent *AEvent) override;
	void keyPressEvent(QKeyEvent *AEvent) override;
	void wheelEvent(QWheelEvent *AEvent) override;
	void paintEvent(QPaintEvent *AEvent) override;
	void resizeEvent(QResizeEvent *AEvent) override;
signals:
	void messageUrlClicked(const QUrl &AUrl);
private:
	// The style can be destroyed/reloaded while this view is still alive.
	QPointer<SimpleMessageStyle> FStyle;
	IMessageStyleOptions FOptions;
	MessageListModel *FModel;
	MessageItemDelegate *FDelegate;
	int FVimRow = -1;
	int FVimDocPos = 0;
	bool FVimCursorVisible = false;
	int FVimSelRowA = -1;
	int FVimSelPosA = 0;
	int FVimSelRowB = -1;
	int FVimSelPosB = 0;
	bool FVimSelActive = false;
	bool FVimVisualLine = false;
	int FVimSearchRow = -1;
	int FVimSearchPos = 0;
	int FVimSearchLen = 0;
	int FVimFlashRow = -1;
	int FVimFlashFrom = 0;
	int FVimFlashTo = 0;
	QTimer FVimFlashTimer;
	int FMouseAnchorRow = -1;
	int FMouseAnchorPos = 0;
	bool FMouseDragging = false;
	qreal FWheelRemainder = 0;
};

#endif // MESSAGELISTVIEW_H
