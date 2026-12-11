#include "textmanager.h"

#include <QRegularExpression>
#include <QTextBlock>
#include <QTextCursor>

#include <algorithm>
#include <functional>

TextManager::TextManager()
{

}

QString TextManager::getDocumentBody(const QTextDocument &ADocument)
{
	QRegularExpression body("<body[^>]*>(.*)</body>",
		QRegularExpression::CaseInsensitiveOption|QRegularExpression::DotMatchesEverythingOption);

	QString html = ADocument.toHtml();
	QRegularExpressionMatch bodyMatch = body.match(html);
	html = bodyMatch.hasMatch() ? bodyMatch.captured(1).trimmed() : html;

	// QTextDocument wraps every line in a <p> block.  Message style templates
	// append their marks after %message%; if the wrapper stays block-based,
	// every mark (receipts, read markers, OMEMO) moves to a separate line.
	// Keep the content inline: a single paragraph becomes a span, multiple
	// paragraphs become spans separated by <br />.
	if (html.first(3).compare(QString("<p "), Qt::CaseInsensitive)==0
		&& html.last(4).compare(QString("</p>"), Qt::CaseInsensitive)==0)
	{
		if (html.count(QString("</p>"),Qt::CaseInsensitive)==1)
		{
			html.replace(1, 1, "span");
			html.replace(html.length() - 2, 1, "span");
		}
		else
		{
			static const QRegularExpression pBoundary("</p>\\s*<p([^>]*)>",
				QRegularExpression::CaseInsensitiveOption);
			static const QRegularExpression pStart("<p([^>]*)>",
				QRegularExpression::CaseInsensitiveOption);
			html.replace(pBoundary,QStringLiteral("</span><br /><span\\1>"));
			QRegularExpressionMatch startMatch = pStart.match(html);
			if (startMatch.hasMatch())
				html.replace(startMatch.capturedStart(),startMatch.capturedLength(),
					QStringLiteral("<span%1>").arg(startMatch.captured(1)));
			html.replace(QStringLiteral("</p>"),QStringLiteral("</span>"),Qt::CaseInsensitive);
		}
	}

	return html;
}

QString TextManager::getTextFragmentHref(const QTextDocumentFragment &AFragment)
{
	if (AFragment.isEmpty())
		return QString();

	QString href;

	QTextDocument doc;
	QTextCursor cursor(&doc);
	cursor.insertFragment(AFragment);

	QTextBlock block = doc.firstBlock();
	while (block.isValid())
	{
		for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
		{
			const QTextCharFormat format = it.fragment().charFormat();

			// ImageViewer stores the original (non-shortened) URL in a custom
			// format property so that copying the link retrieves the full URL
			// instead of the shortened visible text.
			QString fragmentHref = format.property(TMI_IMAGE_LINK_URL).toString();
			if (fragmentHref.isEmpty())
			{
				if (!format.isAnchor())
					return QString();

				fragmentHref = format.anchorHref();
			}

			if (href.isNull())
				href = fragmentHref;
			else if (href != fragmentHref)
				return QString();
		}
		block = block.next();
	}

	return href;
}

void TextManager::insertQuotedFragment(QTextCursor ACursor, const QTextDocumentFragment &AFragment)
{
	if (!AFragment.isEmpty())
	{
		QTextDocument doc;
		QTextCursor cursor(&doc);
		cursor.insertFragment(AFragment);

		cursor.movePosition(QTextCursor::Start);
		do { cursor.insertText("> "); } while (cursor.movePosition(QTextCursor::NextBlock));
		cursor.select(QTextCursor::Document);

		ACursor.beginEditBlock();
		if (!ACursor.atBlockStart())
			ACursor.insertText("\n");
		ACursor.insertFragment(cursor.selection());
		ACursor.insertText("\n");
		ACursor.endEditBlock();
	}
}

QTextDocumentFragment TextManager::getTrimmedTextFragment(const QTextDocumentFragment &AFragment, bool APlainText)
{
	QTextDocument doc;
	QTextCursor cursor(&doc);
	if (APlainText)
	{
		QString text = AFragment.toPlainText();
		text.remove(QChar::Null);
		text.remove(QChar::ObjectReplacementCharacter);
		cursor.insertText(text);
	}
	else
	{
		cursor.insertFragment(AFragment);
	}

	cursor.movePosition(QTextCursor::Start);
	while (cursor.movePosition(QTextCursor::NextCharacter,QTextCursor::KeepAnchor) && cursor.selectedText().trimmed().isEmpty())
		cursor.removeSelectedText();

	cursor.movePosition(QTextCursor::End);
	while (cursor.movePosition(QTextCursor::PreviousCharacter,QTextCursor::KeepAnchor) && cursor.selectedText().trimmed().isEmpty())
		cursor.removeSelectedText();

	cursor.select(QTextCursor::Document);
	return cursor.selection();
}

// Zero-width characters are used as invisible anchors by the message marks
// plugins. They are not part of the text the user wrote. The body bound
// characters are stripped too: they are transient markers which the style
// engine removes right after the insertion, this only defends against a
// stray one surviving the resolution.
static bool isInvisibleMarkChar(const QChar &AChar)
{
	const ushort code = AChar.unicode();
	return code==0x200B || code==0x200C || code==0x200D
		|| (code>=0x2060 && code<=0x206F)
		|| code==0xFFF9 || code==0xFFFA;
}

static QString stripInvisibleMarks(const QString &AText)
{
	QString result;
	result.reserve(AText.size());
	for (int i=0; i<AText.size(); ++i)
		if (!isInvisibleMarkChar(AText.at(i)))
			result += AText.at(i);
	return result;
}

static QString fragmentToCopyableText(const QTextDocumentFragment &AFragment)
{
	if (AFragment.isEmpty())
		return QString();

	QTextDocument doc;
	QTextCursor cursor(&doc);
	cursor.insertFragment(AFragment);

	// The text of the links of the images is shortened for the display, the full
	// urls are copied instead of them.
	QHash<int, QPair<int, QString> > links;
	for (QTextBlock block = doc.begin(); block.isValid(); block = block.next())
	{
		for (QTextBlock::Iterator it = block.begin(); !it.atEnd(); ++it)
		{
			const QTextFragment fragment = it.fragment();
			const QTextCharFormat format = fragment.charFormat();
			if (format.hasProperty(TMI_IMAGE_LINK_URL))
				links.insert(fragment.position(), qMakePair(fragment.length(), format.stringProperty(TMI_IMAGE_LINK_URL)));
		}
	}

	// The links are replaced from the last one, so that the positions of the
	// others stay valid.
	QList<int> positions = links.keys();
	std::sort(positions.begin(), positions.end(), std::greater<int>());
	for (int position : positions)
	{
		const int length = links.value(position).first;
		const QString url = links.value(position).second;
		if (url.isEmpty() || length <= 0)
			continue;
		QTextCursor replace(&doc);
		replace.setPosition(position);
		replace.setPosition(position + length, QTextCursor::KeepAnchor);
		replace.insertText(url);
	}

	return stripInvisibleMarks(doc.toPlainText());
}

QString TextManager::getCopyableText(const QTextDocumentFragment &AFragment)
{
	return fragmentToCopyableText(AFragment);
}

QString TextManager::getCopyableText(QTextDocument *ADocument, int AStart, int AEnd, const QList< QPair<int,int> > &ABodyRanges)
{
	if (ADocument == NULL || AStart >= AEnd)
		return QString();

	// The callers pass the exclusive end of the selection, which may be the
	// position behind the last character; the document addresses are clamped.
	const int lastPosition = ADocument->characterCount() - 1;
	AStart = qBound(0, AStart, lastPosition);
	AEnd = qBound(0, AEnd, lastPosition);
	if (AStart >= AEnd)
		return QString();

	// Only the message bodies of the selection are copied: the sender, the
	// time and the service marks live outside of the ranges registered by
	// the style engine (see IMessageDocumentContextManager).
	QStringList parts;
	for (const QPair<int,int> &range : ABodyRanges)
	{
		const int start = qMax(AStart,range.first);
		const int end = qMin(AEnd,range.second);
		if (start >= end)
			continue;

		QTextCursor cursor(ADocument);
		cursor.setPosition(start);
		cursor.setPosition(end,QTextCursor::KeepAnchor);
		const QString part = fragmentToCopyableText(cursor.selection());
		if (!part.isEmpty())
			parts.append(part);
	}

	if (parts.isEmpty())
	{
		// A selection which covers no message body (a status line, a date
		// separator, a style without registered bounds) copies itself.
		QTextCursor cursor(ADocument);
		cursor.setPosition(AStart);
		cursor.setPosition(AEnd,QTextCursor::KeepAnchor);
		return fragmentToCopyableText(cursor.selection());
	}
	return parts.join(QChar::LineFeed);
}

QString TextManager::getElidedString(const QString &AString, Qt::TextElideMode AMode, int AMaxChars)
{
	if (AString.length()>AMaxChars && AMaxChars>3)
	{
		int stringChars = AMode!=Qt::ElideNone ? AMaxChars-3 : AMaxChars;

		QString string;
		if (AMode == Qt::ElideRight)
		{
			string = AString.left(stringChars);
			string.replace(QChar::LineFeed, QChar::Space);
			string.append("...");
		}
		else if (AMode == Qt::ElideLeft)
		{
			string = AString.right(stringChars);
			string.prepend("...");
		}
		else if (AMode == Qt::ElideMiddle)
		{
			QString leftString = AString.left(stringChars/2);
			QString rightString = AString.right(stringChars - stringChars/2);
			string = leftString+"..."+rightString;
		}
		else
		{
			string = AString.left(stringChars);
		}

		return string;
	}
	return AString;
}
