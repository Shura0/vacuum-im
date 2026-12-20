#ifndef MESSAGEVIEWRANGE_H
#define MESSAGEVIEWRANGE_H

#include <interfaces/imessagedocumentcontext.h>

#include <QList>
#include <QPair>
#include <QTextCursor>
#include <QTextDocument>

// The trailing service marks of a message live in a very short run of
// zero-width locator characters, and several plugins put such runs next to
// each other. A whole-document QTextDocument::find(token) can therefore match
// an older message (a hash collision, or a substring straddling two older
// tokens) and patch the wrong glyph. These helpers restrict the search to the
// region of the document owned by one message.

// MessageWidgets registers one body range per message right after the style
// engine appends it. The marks follow the body in the same table cell, so the
// region starts at the end of this message's body and stops where the next
// message's body begins (the end of the document for the last message).
//
// The message is identified by a MessageDocumentContext: its QTextCursor
// marker is created just before the content is inserted and follows the
// content through later edits (trimming, in-place patches). The start of the
// inserted content is marker.position()+1 (0 for a context created in an
// empty document). The body range with the smallest start at or after that
// position belongs to this message.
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

// Finds AToken only inside the owning message's marks region. Returns false
// when the context is gone (the message was trimmed from the view) or the
// token is not in that region. AFound is left untouched on failure.
inline bool findMessageToken(QTextDocument *ADocument,
                             const IMessageDocumentContextManager *AManager,
                             const MessageDocumentContext &AContext,
                             const QString &AToken,
                             QTextCursor &AFound)
{
	if (ADocument==NULL || AToken.isEmpty())
		return false;

	// No context manager (e.g. an older MessageWidgets build): keep the old
	// whole-document lookup so the marks are still rendered. With a manager
	// present, a message without a registered context must not be searched
	// document-wide - that is exactly how a stray token patched a wrong mark.
	if (AManager==NULL)
	{
		QTextCursor found = ADocument->find(AToken);
		if (found.isNull())
			return false;
		AFound = found;
		return true;
	}
	if (AContext.id==0)
		return false;

	int from = -1, to = -1;
	if (!messageMarksRange(ADocument,AManager,AContext,from,to))
		return false;

	QTextCursor found = ADocument->find(AToken,from);
	if (found.isNull() || found.selectionStart()<from || found.selectionEnd()>to)
		return false;
	AFound = found;
	return true;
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
