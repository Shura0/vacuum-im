#ifndef MESSAGEVIEWDOCUMENTS_H
#define MESSAGEVIEWDOCUMENTS_H

#include <QAbstractScrollArea>
#include <QTextBrowser>
#include <QWidget>
#include <interfaces/imessageviewdocumentprovider.h>

// Resolves the document which holds a message's rendered content in either
// view mode: the classic shared QTextBrowser or the per-message list view.
inline QTextDocument *messageDocumentFor(QWidget *AViewWidget, const QString &AMessageId)
{
	if (AViewWidget==nullptr || AMessageId.isEmpty())
		return nullptr;
	IMessageViewDocumentProvider *provider =
		qobject_cast<IMessageViewDocumentProvider *>(AViewWidget);
	if (provider!=nullptr)
		return provider->documentForMessage(AMessageId);
	QTextBrowser *browser = qobject_cast<QTextBrowser *>(AViewWidget);
	return browser!=nullptr ? browser->document() : nullptr;
}

inline int messageViewWidth(QWidget *AViewWidget)
{
	// The tab stop must be measured against the document text width, i.e. the
	// viewport, not the widget frame with its scrollbar - otherwise the glyph
	// runs past the text width and wraps onto a new line.
	QAbstractScrollArea *area = qobject_cast<QAbstractScrollArea *>(AViewWidget);
	if (area!=nullptr && area->viewport()!=nullptr)
		return area->viewport()->width();
	return AViewWidget!=nullptr ? AViewWidget->width() : 0;
}

// Width available for the right-aligned mark run. In the per-message view the
// document is laid out with its own text width, which is the correct geometry;
// the classic browser keeps the viewport-based calculation.
inline qreal markUsableWidth(QWidget *AViewWidget, const QTextDocument *ADocument)
{
	if (ADocument==nullptr)
		return messageViewWidth(AViewWidget);
	if (qobject_cast<IMessageViewDocumentProvider *>(AViewWidget)!=nullptr
		&& ADocument->textWidth()>0)
		return ADocument->textWidth()-2*ADocument->documentMargin();
	return messageViewWidth(AViewWidget) - 2*ADocument->documentMargin();
}

#endif // MESSAGEVIEWDOCUMENTS_H
