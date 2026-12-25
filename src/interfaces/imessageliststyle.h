#ifndef IMESSAGELISTSTYLE_H
#define IMESSAGELISTSTYLE_H

#include <QPoint>
#include <QString>
#include <QTextCharFormat>
#include <QTextDocumentFragment>
#include <QWidget>
#include <interfaces/imessagestylemanager.h>

// Additive interface for a chat view which renders each message into its own
// QTextDocument (one model row per message), instead of one shared document.
// Optional: styles which do not implement it keep the classic QTextBrowser
// view. No existing IMessageStyle method changes.
class IMessageListStyle
{
public:
	virtual QWidget *createMessageListWidget(const IMessageStyleOptions &AOptions, QWidget *AParent) = 0;
	virtual bool appendMessageToList(QWidget *AWidget, const QString &AHtml,
		const IMessageStyleContentOptions &AOptions) = 0;
	// A live correction replaces the row of the message it references instead
	// of appending a second visible row. Returns false if that row is gone
	// (trimmed/cleared), so the caller can append the correction normally.
	virtual bool appendCorrectionToList(QWidget *AWidget, const QString &AReplaceId,
		const QString &AHtml, const IMessageStyleContentOptions &AOptions) = 0;
	virtual void clearMessageList(QWidget *AWidget) = 0;
	virtual QTextDocumentFragment messageListSelection(QWidget *AWidget) const = 0;
	virtual QTextCharFormat messageListFormatAt(QWidget *AWidget, const QPoint &APosition) const = 0;
	virtual QTextDocumentFragment messageListFragmentAt(QWidget *AWidget, const QPoint &APosition) const = 0;
};

Q_DECLARE_INTERFACE(IMessageListStyle, "Vacuum.Plugin.IMessageListStyle/1.0")

#endif // IMESSAGELISTSTYLE_H
