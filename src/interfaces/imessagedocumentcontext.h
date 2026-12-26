#ifndef IMESSAGEDOCUMENTCONTEXT_H
#define IMESSAGEDOCUMENTCONTEXT_H

#include <QList>
#include <QPair>
#include <QPointer>
#include <QTextCursor>
#include <QTextDocument>

// Identifies one message inside a QTextDocument managed by MessageWidgets.
// The marker is maintained by QTextCursor, while id and generation keep the
// context stable when other messages are removed or the document is cleared.
struct MessageDocumentContext
{
    QPointer<QTextDocument> document;
    QTextCursor marker;
    quint64 generation = 0;
    quint64 id = 0;
    bool atStart = false;
    QString messageId;   // set by the mark plugins for reanchoring after a patch
};

// Owns message-boundary bookkeeping for text-based message views. Feature
// plugins can keep a MessageDocumentContext, but must not manage the shared
// marker list themselves.
class IMessageDocumentContextManager
{
public:
    virtual bool beginMessageContext(QTextDocument *ADocument, MessageDocumentContext &AContext) = 0;
    virtual bool isMessageContextValid(const MessageDocumentContext &AContext) const = 0;
    // Returns the position where the next message's content starts, or -1 if
    // this is the last message. The position is an exclusive upper bound for
    // this message's own content.
    virtual int nextMessagePosition(const MessageDocumentContext &AContext) const = 0;
    // Invalidates every context associated with a full document reset.
    virtual void resetMessageContexts(QTextDocument *ADocument) = 0;
    // Call before removing a range containing whole messages. This removes
    // contexts and message bodies whose start lies in [APosition, APosition + ALength).
    virtual void removeMessageContextsInRange(QTextDocument *ADocument, int APosition, int ALength) = 0;

    // The copyable body of a message: the range between the sender/time cells
    // and the service marks. The style engine registers it right after
    // appending a message. The bounds are stored in QTextCursors, which the
    // document keeps valid through the later edits (trimming, in-place
    // patches), so no marker characters are ever placed into the text -
    // font coverage decided the invisibility of such characters and that was
    // fragile (Windows fonts paint the Specials block as glyph boxes).
    virtual bool registerMessageBody(QTextDocument *ADocument, int AStart, int AEnd) = 0;
    // The [start,end) ranges of all registered message bodies of the
    // document, in document order. Views which copy a selection intersect
    // it with these ranges (see TextManager::getCopyableText).
    virtual QList< QPair<int,int> > messageBodyRanges(QTextDocument *ADocument) const = 0;
    // messagecorrect moves a rendered block to the place of the message it
    // corrects. Contexts captured before that move become stale and must be
    // invalidated, otherwise a late receipt patches a different message.
    // Only the boundary markers are dropped; body ranges stay for copying.
    virtual void invalidateMessageContexts(QTextDocument *ADocument) = 0;
    // messagecorrect moves a message block in place; reanchor the contexts of
    // that message to the new position so its marks still patch correctly.
    virtual void reanchorMessage(QTextDocument *ADocument, const QString &AMessageId, int APosition) = 0;
};

Q_DECLARE_INTERFACE(IMessageDocumentContextManager, "Vacuum.Plugin.IMessageDocumentContextManager/2.2")

#endif // IMESSAGEDOCUMENTCONTEXT_H
