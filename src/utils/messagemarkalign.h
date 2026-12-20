#ifndef MESSAGEMARKALIGN_H
#define MESSAGEMARKALIGN_H

#include <QFontMetricsF>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextOption>

// Right-align one visible mark glyph of a message. The tab character is
// inserted by code because Qt's HTML parser drops tabs; the RightTab stop
// puts the glyph cluster against the view's right border. Used by the live
// chat view (receipts) and by the style options preview, so the two cannot
// drift apart.
inline void alignMarkGlyph(QTextBrowser *ABrowser, int AGlyphPos, const QString &AGlyph)
{
	if (ABrowser==NULL || ABrowser->document()==NULL || AGlyphPos < 0)
		return;
	QTextDocument *document = ABrowser->document();
	const qreal usableWidth = ABrowser->viewport()->width() - 2*document->documentMargin();
	const QFontMetricsF metrics(ABrowser->font());
	const qreal markerWidth = metrics.horizontalAdvance(AGlyph) + 8;
	if (usableWidth <= markerWidth)
		return;

	// A repeated check glyph of a different kind must stay in the same run.
	// Leave an existing tab in place as well.
	const QTextBlock block = document->findBlock(AGlyphPos);
	const int offset = AGlyphPos - block.position();
	const QChar prev = offset>0 ? block.text().at(offset-1) : QChar();
	if (prev!=QChar(0x0009) && prev!=QChar(0x2713) && prev!=QChar(0x2714))
	{
		QTextCursor tabCursor(document);
		tabCursor.setPosition(AGlyphPos);
		tabCursor.insertText(QChar(0x0009));
	}

	QTextCursor blockCursor(document);
	blockCursor.setPosition(AGlyphPos);
	QTextBlockFormat blockFormat = blockCursor.block().blockFormat();
	QList<QTextOption::Tab> tabs = blockFormat.tabPositions();
	int rightTab = -1;
	for (int i=0; i<tabs.count(); ++i)
	{
		if (tabs.at(i).type == QTextOption::RightTab)
		{
			rightTab = i;
			break;
		}
	}
	QTextOption::Tab tab;
	tab.type = QTextOption::RightTab;
	tab.position = usableWidth - markerWidth;
	if (rightTab>=0)
		tabs[rightTab] = tab;
	else
		tabs.append(tab);
	blockFormat.setTabPositions(tabs);
	blockCursor.setBlockFormat(blockFormat);
}

#endif // MESSAGEMARKALIGN_H
