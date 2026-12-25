#ifndef IMESSAGEVIEWDOCUMENTPROVIDER_H
#define IMESSAGEVIEWDOCUMENTPROVIDER_H

#include <QString>
#include <QTextDocument>
#include <interfaces/imessagestylemanager.h>

// Implemented by chat view widgets which own one QTextDocument per message
// (instead of one shared QTextBrowser document). Feature plugins use it to
// patch an individual message without assuming a QTextBrowser.
class IMessageViewDocumentProvider
{
public:
	virtual QTextDocument *documentForMessage(const QString &AMessageId) const = 0;
	// Re-renders one message row (a correction replaces the row, it does not
	// move a block in a shared document).
	virtual void replaceMessageContent(const QString &AMessageId, const QString &AHtml,
		const IMessageStyleContentOptions &AOptions) = 0;
	// Scrolls the view so this message's row is at the top; false if the row
	// is no longer in the model (trimmed or cleared).
	virtual bool scrollToMessage(const QString &AMessageId) = 0;
	// Re-renders one row from the model's current data (store-owned marks,
	// reactions, etc. changed after the message was shown).
	virtual bool refreshMessage(const QString &AMessageId) = 0;
	// Updates the store-owned delivery/display marks of a row and re-renders it.
	// A negative value leaves that state unchanged.
	virtual bool updateMessageMarks(const QString &AMessageId, int AReceiptState, int ADisplayedState) = 0;
	// The copyable body range inside the rendered row document.
	virtual bool bodyRange(const QString &AMessageId, int &AStart, int &AEnd) const = 0;
};

Q_DECLARE_INTERFACE(IMessageViewDocumentProvider, "Vacuum.Plugin.IMessageViewDocumentProvider/1.0")

#endif // IMESSAGEVIEWDOCUMENTPROVIDER_H
