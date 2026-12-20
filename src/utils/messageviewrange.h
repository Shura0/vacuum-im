#ifndef MESSAGEVIEWRANGE_H
#define MESSAGEVIEWRANGE_H

#include <interfaces/imessagedocumentcontext.h>

#include <QList>
#include <QPair>
#include <QTextCursor>
#include <QTextDocument>

// The trailing service marks of a message live in a short run at the end of
// its body cell. This helper finds that region from the message's document
// context and the registered body ranges: it starts at the end of this
// message's body and stops where the next message's body begins. Mark plugins
// resolve their own visible glyph inside it once, then patch through a live
// anchor from IMessageDocumentContextManager. Nothing invisible is searched
// for, so a short locator can no longer collide with an older message.

inline bool messageMarksRange(QTextDocument *ADocument,
                              const IMessageDocumentContextManager *AManager,
                              const MessageDocumentContext &AContext,
                              int &AFrom, int &ATo)
{
    AFrom = ATo = -1;
    if (ADocument==NULL || AManager==NULL || AContext.document.data()!=ADocument
        || !AManager->isMessageContextValid(AContext))
        return false;

    const int start = AContext.atStart ? 0 : AContext.marker.position()+1;
    const QList< QPair<int,int> > bodies = AManager->messageBodyRanges(ADocument);
    int index = -1;
    for (int i=0; i<bodies.count(); i++)
    {
        if (bodies.at(i).first >= start)
        {
            index = i;
            break;
        }
    }
    if (index < 0)
        return false;

    AFrom = bodies.at(index).second;
    ATo = index+1 < bodies.count() ? bodies.at(index+1).first : ADocument->characterCount()-1;
    return AFrom >= 0 && AFrom <= ATo;
}

// Resolves a visible mark glyph inside this one message's marks region and
// registers it as a live anchor for later patches. The glyph is visible text
// (a check or a pencil), not a hidden hash locator: a collision can only be
// with another mark of the same message, never with an older message.
inline bool registerMarkAnchor(QTextDocument *ADocument,
                               IMessageDocumentContextManager *AManager,
                               const MessageDocumentContext &AContext,
                               const QString &AKey, const QString &AGlyph,
                               int &APosition)
{
    APosition = -1;
    if (ADocument==NULL || AManager==NULL || AGlyph.isEmpty())
        return false;
    int from = -1, to = -1;
    if (!messageMarksRange(ADocument,AManager,AContext,from,to))
        return false;
    const QTextCursor found = ADocument->find(AGlyph,from);
    if (found.isNull() || found.selectionStart()<from || found.selectionEnd()>to)
        return false;
    APosition = found.selectionStart();
    return AManager->registerMessageMark(ADocument,AContext.id,AKey,APosition);
}

#endif // MESSAGEVIEWRANGE_H
