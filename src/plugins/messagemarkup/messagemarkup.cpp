#include "messagemarkup.h"

#include <definitions/messagewriterorders.h>
#include <definitions/namespaces.h>
#include <utils/logger.h>
#include <QDomElement>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QStandardPaths>
#include <QTextStream>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>

// The markup ranges are counted in unicode code points of <body/>, while the
// rendered document has its own positions: MessageProcessor::convertBodyToHtml()
// expands tabs and space runs to entity sequences and the HTML parser may even
// collapse some of the plain spaces left between them, so the rendered text is
// not a fixed-length transform of the body. The map is therefore not guessed
// from the conversion rules but computed by walking the body and the rendered
// text in parallel: every non-whitespace character must match, a whitespace
// run of the body is aligned to the whitespace run of the text, and any other
// desynchronization resynchronizes the walker at the next common character.
// The result holds the document position of each body code point and the end
// of the rendered body text as the last element.
static bool isBodySpace(QChar AChar)
{
	return AChar == QLatin1Char(' ') || AChar == QLatin1Char('\t');
}

static bool isTextSpace(QChar AChar)
{
	return AChar == QLatin1Char(' ') || AChar == QChar(0xA0) || AChar == QLatin1Char('\t');
}

static bool isTextBreak(QChar AChar)
{
	return AChar == QLatin1Char('\n') || AChar == QChar(0x2028) || AChar == QChar(0x2029);
}

static QVector<int> bodyPositionMap(const QString &ABody, const QString &AText)
{
	const int bodyLen = ABody.length();
	const int textLen = AText.length();

	QVector<int> map;
	int i = 0;
	int p = 0;
	while (i < bodyLen)
	{
		const QChar ch = ABody.at(i);
		const bool surrogate = ch.isHighSurrogate() && i+1 < bodyLen && ABody.at(i+1).isLowSurrogate();

		if (isBodySpace(ch))
		{
			// A whitespace run of the body is rendered as a whitespace run of
			// an own length (entities, possible collapses). The code points of
			// the run are clamped to the rendered run end - a range boundary
			// inside a whitespace run makes no visual difference anyway.
			const int dStart = p;
			int runLen = 0;
			while (i < bodyLen && isBodySpace(ABody.at(i)))
			{
				i++;
				runLen++;
			}
			int dEnd = p;
			while (dEnd < textLen && isTextSpace(AText.at(dEnd)))
				dEnd++;
			p = dEnd;

			const int span = dEnd - dStart;
			for (int t=0; t<runLen; t++)
				map.append(dStart + qMin(t,span));
			continue;
		}

		map.append(p);
		if (p >= textLen)
		{
			// The rendered body text is over; the rest of the map stays at the
			// body end, the ranges there resolve to empty ones.
			i += surrogate ? 2 : 1;
			continue;
		}

		if (ch == QLatin1Char('\n'))
		{
			if (isTextBreak(AText.at(p)))
				p++;
			i++;
			continue;
		}

		// The character must be present in the text at the walker position; an
		// unexpected desynchronization (some entity or whitespace quirk) moves
		// the walker to the next occurrence of the character.
		if (AText.at(p) != ch)
		{
			int q = p;
			while (q < textLen && AText.at(q) != ch)
				q++;
			if (q >= textLen)
			{
				p = textLen;
				i += surrogate ? 2 : 1;
				continue;
			}
			p = q;
		}
		p += surrogate ? 2 : 1;
		i += surrogate ? 2 : 1;
	}

	map.append(p);
	return map;
}

// Reads a plain string value from the [General] section of the KDE global
// settings. QSettings is not used here: opening kdeglobals by the absolute
// path fills the keys but returns empty values in this Qt version, while the
// file itself is a small stable INI.
static QString kconfigEntry(const QString &AKey)
{
	const QString path = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/kdeglobals");
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		return QString();

	QTextStream in(&file);
	in.setEncoding(QStringConverter::Utf8);
	bool general = false;
	while (!in.atEnd())
	{
		const QString line = in.readLine().trimmed();
		if (line.startsWith(QLatin1Char('[')))
		{
			general = (line == QStringLiteral("[General]"));
			continue;
		}
		if (general && line.startsWith(AKey + QLatin1Char('=')))
			return line.section(QLatin1Char('='),1);
	}
	return QString();
}

// The system fixed font for the chat rendering. The generic "monospace"
// family of QFontDatabase::systemFont() resolves through fontconfig to its
// own default (DejaVu Sans Mono), which ignores the fixed font configured in
// the desktop environment. The KDE global settings are read directly to use
// the font the user actually sees in the other applications; its transaction
// string format is "family,pointSize,pixelSize,style,weight,...".
static QFont systemFixedFont()
{
	const QStringList parts = kconfigEntry(QStringLiteral("fixed")).split(QLatin1Char(','));

	if (parts.count() >= 2 && !parts.at(0).isEmpty())
	{
		QFont font(parts.at(0));
		bool ok = false;
		const qreal points = parts.at(1).toDouble(&ok);
		if (ok && points > 0)
			font.setPointSizeF(points);
		if (parts.count() >= 3)
		{
			const int pixels = parts.at(2).toInt(&ok);
			if (ok && pixels > 0)
				font.setPixelSize(pixels);
		}
		if (parts.count() >= 5)
		{
			const int weight = parts.at(4).toInt(&ok);
			if (ok && weight >= 100 && weight <= 900)
				font.setWeight(static_cast<QFont::Weight>(weight));
		}
		return font;
	}
	return QFontDatabase::systemFont(QFontDatabase::FixedFont);
}

// Applies the configured fixed font to a markup format: the family and the
// explicitly set point size of the system fixed font, so the code matches the
// fixed font of the desktop environment including the user font tuning.
static void applyFixedFont(QTextCharFormat &AFormat)
{
	const QFont font = systemFixedFont();
	AFormat.setFontFamilies(QStringList() << font.family());
	if (font.pointSizeF() > 0)
		AFormat.setFontPointSize(font.pointSizeF());
}

// Resolves the 'start'/'end' code point attributes of a markup element to the
// document positions. The ranges are clamped to the body and the invalid or
// empty ones produce a null range.
static QPair<int,int> markupRange(const QVector<int> &APositionMap, const QDomElement &AElem)
{
	if (APositionMap.isEmpty())
		return qMakePair(-1,-1);

	bool okStart = false, okEnd = false;
	int start = AElem.attribute("start").toInt(&okStart);
	int end = AElem.attribute("end").toInt(&okEnd);
	if (!okStart || !okEnd)
		return qMakePair(-1,-1);

	start = qBound(0, start, APositionMap.count() - 1);
	end = qBound(start, end, APositionMap.count() - 1);

	int first = APositionMap.at(start);
	int last = APositionMap.at(end);
	if (last <= first)
		return qMakePair(-1,-1);

	return qMakePair(first,last);
}

MessageMarkup::MessageMarkup()
{
	FMessageProcessor = NULL;
	FDiscovery = NULL;
}

MessageMarkup::~MessageMarkup()
{
	if (FMessageProcessor)
		FMessageProcessor->removeMessageWriter(MWO_MESSAGEMARKUP,this);
}

void MessageMarkup::pluginInfo(IPluginInfo *APluginInfo)
{
	APluginInfo->name = tr("Message Markup");
	APluginInfo->description = tr("Renders the XEP-0428 message markup of the incoming messages");
	APluginInfo->version = "1.0";
	APluginInfo->author = "Vacuum-IM";
	APluginInfo->homePage = "http://www.vacuum-im.org";
	APluginInfo->dependences.append(QUuid(MESSAGEPROCESSOR_UUID));
	APluginInfo->dependences.append(QUuid(SERVICEDISCOVERY_UUID));
}

bool MessageMarkup::initConnections(IPluginManager *APluginManager, int &AInitOrder)
{
	Q_UNUSED(AInitOrder);

	IPlugin *plugin = APluginManager->pluginInterface("IMessageProcessor").value(0,NULL);
	if (plugin)
	{
		FMessageProcessor = qobject_cast<IMessageProcessor *>(plugin->instance());
	}

	plugin = APluginManager->pluginInterface("IServiceDiscovery").value(0,NULL);
	if (plugin)
	{
		FDiscovery = qobject_cast<IServiceDiscovery *>(plugin->instance());
	}

	return FMessageProcessor != NULL;
}

bool MessageMarkup::initObjects()
{
	if (FDiscovery)
	{
		IDiscoFeature dfeature;
		dfeature.var = NS_MESSAGE_MARKUP;
		dfeature.active = true;
		dfeature.name = tr("Message Markup");
		dfeature.description = tr("Supports the message markup rendering");
		FDiscovery->insertDiscoFeature(dfeature);
	}

	FMessageProcessor->insertMessageWriter(MWO_MESSAGEMARKUP,this);
	return true;
}

bool MessageMarkup::writeMessageHasText(int AOrder, Message &AMessage, const QString &ALang)
{
	Q_UNUSED(AOrder); Q_UNUSED(AMessage); Q_UNUSED(ALang);
	// The markup styles the body text, it never carries a text of its own.
	return false;
}

bool MessageMarkup::writeTextToMessage(int AOrder, QTextDocument *ADocument, Message &AMessage, const QString &ALang)
{
	Q_UNUSED(AOrder); Q_UNUSED(ADocument); Q_UNUSED(AMessage); Q_UNUSED(ALang);
	return false;
}

QDomElement MessageMarkup::findMarkup(const Message &AMessage, const QString &ALang) const
{
	// A message may carry a markup for each content language; the ranges of a
	// markup of another language must not be applied to this body. The markup
	// without a language describes the body without a language as well.
	QDomElement first;
	int count = 0;
	QDomElement elem = AMessage.stanza().firstElement("markup",NS_MESSAGE_MARKUP);
	while (!elem.isNull())
	{
		if (elem.namespaceURI() == NS_MESSAGE_MARKUP)
		{
			if (elem.attribute("xml:lang") == ALang)
				return elem;
			if (first.isNull())
				first = elem;
			count++;
		}
		elem = elem.nextSiblingElement("markup");
	}

	// A message rendered without a language (the default body) with a single
	// markup element: that markup describes this body even if it names a
	// language explicitly. With several markups the language must match, so
	// the ranges of a foreign language markup are never applied here.
	return (ALang.isEmpty() && count==1) ? first : QDomElement();
}

void MessageMarkup::applySpan(QTextDocument *ADocument, const QVector<int> &APositionMap, const QDomElement &ASpanElem) const
{
	QPair<int,int> range = markupRange(APositionMap,ASpanElem);
	if (range.first < 0)
		return;

	// The semantic elements of the span are merged into the character formats,
	// so the anchors and the formats of the other spans survive on the range.
	QTextCursor cursor(ADocument);
	cursor.setPosition(range.first);
	cursor.setPosition(range.second,QTextCursor::KeepAnchor);

	QTextCharFormat format;
	bool empty = true;
	QDomElement child = ASpanElem.firstChildElement();
	while (!child.isNull())
	{
		const QString tag = child.tagName();
		if (tag == "emphasis")
		{
			format.setFontItalic(true);
			empty = false;
		}
		else if (tag == "strong")
		{
			format.setFontWeight(QFont::Bold);
			empty = false;
		}
		else if (tag == "code")
		{
			applyFixedFont(format);
			empty = false;
		}
		else if (tag == "deleted")
		{
			format.setFontStrikeOut(true);
			empty = false;
		}
		// Unknown elements of an extension namespace are silently ignored.
		child = child.nextSiblingElement();
	}
	if (!empty)
		cursor.mergeCharFormat(format);
}

void MessageMarkup::applyCodeBlock(QTextDocument *ADocument, const QVector<int> &APositionMap, const QDomElement &ABcodeElem) const
{
	QPair<int,int> range = markupRange(APositionMap,ABcodeElem);
	if (range.first < 0)
		return;

	QTextCursor cursor(ADocument);
	cursor.setPosition(range.first);
	cursor.setPosition(range.second,QTextCursor::KeepAnchor);

	QTextCharFormat format;
	applyFixedFont(format);
	cursor.mergeCharFormat(format);
}

// NOTE (first pass scope): inline <span/> and block <bcode/> are rendered as
// per-range character formats. <list/> and <bquote/> would need a per-paragraph
// indent, but MessageProcessor inserts the body as a single QTextBlock (the \n
// become <br/> line separators inside that block, not paragraph breaks), so a
// block-level indent cannot represent a partial quote/list without indenting the
// whole message. Those elements are therefore recognised but not styled yet.

bool MessageMarkup::writeMessageToText(int AOrder, Message &AMessage, QTextDocument *ADocument, const QString &ALang)
{
	if (AOrder != MWO_MESSAGEMARKUP || ADocument == NULL)
		return false;

	const QString body = AMessage.body(ALang);
	if (body.isEmpty())
		return false;

	const QDomElement markupElem = findMarkup(AMessage,ALang);
	if (markupElem.isNull())
		return false;

	const QVector<int> positionMap = bodyPositionMap(body, ADocument->toPlainText());
	bool changed = false;
	for (QDomElement elem = markupElem.firstChildElement("span"); !elem.isNull(); elem = elem.nextSiblingElement("span"))
	{
		applySpan(ADocument,positionMap,elem);
		changed = true;
	}

	for (QDomElement elem = markupElem.firstChildElement("bcode"); !elem.isNull(); elem = elem.nextSiblingElement("bcode"))
	{
		applyCodeBlock(ADocument,positionMap,elem);
		changed = true;
	}

	// A one shot diagnostic of the font that the markup actually gets: it is
	// the only way to tell the configured fixed font and the generic fallback
	// alias apart from the outside.
	if (changed)
	{
		static bool reported = false;
		if (!reported)
		{
			reported = true;
			const QFont font = systemFixedFont();
			LOG_INFO(QString("[MessageMarkup] fixed font applied: family='%1', pointSize=%2, kdeglobals fixed='%3'")
				.arg(font.family()).arg(font.pointSizeF()).arg(kconfigEntry(QStringLiteral("fixed"))));
		}
	}

	return changed;
}
