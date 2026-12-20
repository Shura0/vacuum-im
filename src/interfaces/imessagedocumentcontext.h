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

    // A named mark anchor of one message. Mark plugins resolve the glyph of
    // their own message once after the atomic insertion and register a live
    // QTextCursor here; a later receipt/displayed marker patches through that
    // cursor. This replaces the invisible searchable locator characters that
    // used to collide between messages in a long chat. Anchors follow edits
    // and are dropped together with their message context on trim/reset.
    virtual bool registerMessageMark(QTextDocument *ADocument, quint64 AContextId,
        const QString &AKey, int APosition) = 0;
    // Null cursor when the message was trimmed or the key is unknown.
    virtual QTextCursor messageMark(QTextDocument *ADocument, quint64 AContextId,
        const QString &AKey) const = 0;
    // An in-place correction patch moves a rendered message block to another
    // position. Cursors registered before that move become stale; call this
    // after such a patch to drop all marks and invalidate their contexts.
    // Body ranges are kept, so copy paths still work until the next render.
    virtual void invalidateMessageMarks(QTextDocument *ADocument) = 0;
};

Q_DECLARE_INTERFACE(IMessageDocumentContextManager, "Vacuum.Plugin.IMessageDocumentContextManager/2.2")

#endif // IMESSAGEDOCUMENTCONTEXT_H
