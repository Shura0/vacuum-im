#include "simplemessagestyle.h"
#include "messagelistview.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QDomDocument>
#include <QHash>
#include <QImage>
#include <QUrl>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextOption>
#include <QScrollBar>
#include <QPointer>
#include <QAbstractTextDocumentLayout>
#include <interfaces/imessagedocumentcontext.h>
#include <utils/options.h>
#include <utils/pluginhelper.h>
#include <definitions/messageviewurlhandlerorders.h>
#include <definitions/messagemarks.h>
#include <definitions/resources.h>
#include <QDesktopServices>
#include <definitions/optionvalues.h>
#include <utils/filestorage.h>
#include <utils/textmanager.h>
#include <utils/options.h>
#include <utils/logger.h>
#include <utils/qtcompat.h>

#define CONSECUTIVE_TIMEOUT                 2*60

#define SCROLL_TIMEOUT                      100
#define SHARED_STYLE_PATH                   RESOURCES_DIR "/" RSR_STORAGE_SIMPLEMESSAGESTYLES "/" FILE_STORAGE_SHARED_DIR

// The keyword of the content template where the message body is placed: the
// sender and the time cells stand before it, the service marks after it.
static const QString MessagePlaceholder = QStringLiteral("%message%");

// Resolves the transient body markers of the just inserted content [AFrom,ATo)
// to a registered body range and removes them from the document. The first
// start marker and the last end marker of the region bound the body: the user
// text may contain either character and those must stay in place.
static void registerMessageBounds(QTextDocument *ADocument, IMessageDocumentContextManager *AManager, int AFrom, int ATo)
{
	const QString startMark = QString(SMS_MESSAGE_BODY_START);
	const QString endMark = QString(SMS_MESSAGE_BODY_END);

	QTextCursor startFound = ADocument->find(startMark, AFrom);
	if (startFound.isNull() || startFound.selectionStart() >= ATo)
		return;
	const int start = startFound.selectionStart();

	int end = -1;
	QTextCursor endFound = ADocument->find(endMark, start+1);
	while (!endFound.isNull() && endFound.selectionStart() < ATo)
	{
		end = endFound.selectionStart();
		endFound = ADocument->find(endMark, endFound.selectionEnd());
	}
	if (end < 0)
		return;

	// The end marker goes first, so the start marker position stays valid;
	// removing the start marker then shifts the body end left by one.
	QTextCursor edit(ADocument);
	edit.setPosition(end);
	edit.setPosition(end+1,QTextCursor::KeepAnchor);
	edit.removeSelectedText();
	edit.setPosition(start);
	edit.setPosition(start+1,QTextCursor::KeepAnchor);
	edit.removeSelectedText();

	AManager->registerMessageBody(ADocument, start, end-1);
}

static const char *SenderColors[] =  {
	"blue", "blueviolet", "brown", "cadetblue", "chocolate", "coral", "cornflowerblue", "crimson",
	"darkblue", "darkcyan", "darkgoldenrod", "darkgreen", "darkmagenta", "darkolivegreen", "darkorange",
	"darkorchid", "darkred", "darksalmon", "darkslateblue", "darkslategrey", "darkturquoise", "darkviolet",
	"deeppink", "deepskyblue", "dodgerblue", "firebrick", "forestgreen", "fuchsia", "gold", "green",
	"hotpink", "indianred", "indigo", "lightcoral", "lightseagreen", "limegreen", "magenta", "maroon",
	"mediumblue", "mediumorchid", "mediumpurple", "mediumseagreen", "mediumslateblue", "mediumvioletred",
	"midnightblue", "navy", "olive", "olivedrab", "orange", "orangered", "orchid", "palevioletred", "peru",
	"purple", "red", "rosybrown", "royalblue", "saddlebrown", "salmon", "seagreen", "sienna", "slateblue",
	"steelblue", "teal", "tomato", "violet"
};
static int SenderColorsCount = sizeof(SenderColors)/sizeof(SenderColors[0]);

// Split a complete QTextDocument (as dumped by TextManager::getDocumentBody) into
// its document wrapper, the <body> content and the trailing part. When there is
// no <body> the whole string is treated as the body.
static void splitHtmlBody(const QString &AHtml, QString &APrefix, QString &ABody, QString &ASuffix)
{
	static const QRegularExpression bodyRegexp("<body[^>]*>(.*)</body>",QRegularExpression::CaseInsensitiveOption|QRegularExpression::DotMatchesEverythingOption);

	QRegularExpressionMatch bodyMatch = bodyRegexp.match(AHtml);
	if (bodyMatch.hasMatch())
	{
		APrefix = AHtml.left(bodyMatch.capturedStart(1));
		ABody = bodyMatch.captured(1).trimmed();
		ASuffix = AHtml.mid(bodyMatch.capturedEnd(1));
	}
	else
	{
		APrefix.clear();
		ABody = AHtml;
		ASuffix.clear();
	}
}

// The whole marks slot is wrapped in an anchor with this href by
// processContentSlots() in the per-message view. Qt keeps the href in the
// char format, so the glyph run can be aligned without any text tokens.
static const char *MarksAnchorHref = "vacuum:marks";

// The right-tab stop is measured from the message cell's left edge, so it
// needs to stay inside the variant's .xxxmessage padding-left.
static int messageCellPadding(const QTextDocument *ADocument)
{
	static const QRegularExpression rx(
		QStringLiteral("\\.xxxmessage\\s*\\{[^}]*padding-left\\s*:\\s*(\\d+)\\s*px"),
		QRegularExpression::DotMatchesEverythingOption);
	const QRegularExpressionMatch match = rx.match(ADocument->defaultStyleSheet());
	return match.hasMatch() ? match.captured(1).toInt() : 0;
}

static void alignRowMarks(QTextDocument *ADocument)
{
	if (ADocument==nullptr || ADocument->textWidth()<=0)
		return;

	struct MarkRange { int start; int end; QTextCharFormat format; };
	QList<MarkRange> ranges;
	int firstPos = -1;
	for (QTextBlock block=ADocument->begin(); block.isValid(); block=block.next())
	{
		for (QTextBlock::iterator it=block.begin(); !it.atEnd(); ++it)
		{
			const QTextFragment fragment = it.fragment();
			if (fragment.charFormat().anchorHref()==QLatin1String(MarksAnchorHref))
			{
				if (firstPos<0)
					firstPos = fragment.position();
				ranges.append({fragment.position(),fragment.position()+fragment.length(),fragment.charFormat()});
			}
		}
	}
	if (firstPos<0)
		return;

	// A right-aligned tab before the run keeps the marks on the body line.
	QTextCursor cursor(ADocument);
	cursor.setPosition(firstPos);
	cursor.movePosition(QTextCursor::PreviousCharacter,QTextCursor::KeepAnchor);
	if (cursor.selectedText()!=QChar(0x0009))
	{
		QTextCursor insert(ADocument);
		insert.setPosition(firstPos);
		insert.insertText(QString(QChar(0x0009)));
		for (MarkRange &range : ranges)
		{
			range.start++;
			range.end++;
		}
	}

	QTextCursor blockCursor(ADocument);
	blockCursor.setPosition(firstPos);
	QTextBlockFormat blockFormat = blockCursor.block().blockFormat();
	QList<QTextOption::Tab> tabs = blockFormat.tabPositions();
	QTextOption::Tab tab;
	tab.type = QTextOption::RightTab;
	// Qt lays text out in textWidth minus the document margins. With a right
	// tab the glyph run ENDS at the stop, so reserve the variant's message
	// cell padding plus a small gap inside the content edge.
	tab.position = qMax<qreal>(1,ADocument->textWidth()-2*ADocument->documentMargin()
		-messageCellPadding(ADocument)-6);
	int rightTab = -1;
	for (int i=0; i<tabs.count(); i++)
		if (tabs.at(i).type==QTextOption::RightTab) { rightTab=i; break; }
	if (rightTab>=0)
		tabs[rightTab] = tab;
	else
		tabs.append(tab);
	blockFormat.setTabPositions(tabs);
	blockCursor.setBlockFormat(blockFormat);

	// The href was only a transport for the range; do not leave an anchor.
	for (const MarkRange &range : ranges)
	{
		QTextCharFormat format = range.format;
		format.setAnchor(false);
		format.setAnchorHref(QString());
		// The <a> wrapper also gives Qt's default link underline; the marks
		// are not links, so drop it along with the anchor.
		format.setFontUnderline(false);
		QTextCursor clear(ADocument);
		clear.setPosition(range.start);
		clear.setPosition(range.end,QTextCursor::KeepAnchor);
		clear.setCharFormat(format);
	}
}

QString SimpleMessageStyle::FSharedPath = QString();

SimpleMessageStyle::SimpleMessageStyle(const QString &AStylePath, QNetworkAccessManager *ANetworkAccessManager, QObject *AParent) : QObject(AParent)
	, FMessageWidgets(nullptr)
{
	if (FSharedPath.isEmpty())
	{
		if (QDir::isRelativePath(SHARED_STYLE_PATH))
			FSharedPath = qApp->applicationDirPath()+"/"+SHARED_STYLE_PATH;
		else
			FSharedPath = SHARED_STYLE_PATH;
	}

	FStylePath = AStylePath;
	FInfo = styleInfo(AStylePath);
	FVariants = styleVariants(AStylePath);
	FNetworkAccessManager = ANetworkAccessManager;

	FScrollTimer.setSingleShot(true);
	FScrollTimer.setInterval(SCROLL_TIMEOUT);
	connect(&FScrollTimer,SIGNAL(timeout()),SLOT(onScrollAfterResize()));

	connect(AParent,SIGNAL(styleWidgetAdded(IMessageStyle *, QWidget *)),SLOT(onStyleWidgetAdded(IMessageStyle *, QWidget *)));

	initStyleSettings();
	loadTemplates();
	loadSenderColors();
}

SimpleMessageStyle::~SimpleMessageStyle()
{

}

void SimpleMessageStyle::setIMessageWidgets(IMessageWidgets *AWidgets)
{
	FMessageWidgets = AWidgets;
	// the views created before the widgets interface was wired can resolve
	// the copyable body ranges of their documents only now
	IMessageDocumentContextManager *contextManager = documentContextManager();
	foreach (QWidget *widget, FWidgetStatus.keys())
	{
		StyleViewer *view = qobject_cast<StyleViewer *>(widget);
		if (view)
			view->setDocumentContextManager(contextManager);
	}
}

bool SimpleMessageStyle::isValid() const
{
	return !FIn_ContentHTML.isEmpty() && !styleId().isEmpty();
}

QString SimpleMessageStyle::styleId() const
{
	return FInfo.value(MSIV_NAME).toString();
}

QList<QWidget *> SimpleMessageStyle::styleWidgets() const
{
	QList<QWidget *> widgets = FWidgetStatus.keys();
	for (const QPointer<MessageListView> &view : FListWidgets)
		if (!view.isNull())
			widgets.append(view.data());
	return widgets;
}

QWidget *SimpleMessageStyle::createWidget(const IMessageStyleOptions &AOptions, QWidget *AParent)
{
	StyleViewer *view = new StyleViewer(AParent);
	if (FNetworkAccessManager)
		view->setNetworkAccessManager(FNetworkAccessManager);
	view->setDocumentContextManager(documentContextManager());
	changeOptions(view,AOptions,true);
	return view;
}

IMessageDocumentContextManager *SimpleMessageStyle::documentContextManager() const
{
	return FMessageWidgets
		? qobject_cast<IMessageDocumentContextManager *>(FMessageWidgets->instance()) : NULL;
}

QString SimpleMessageStyle::senderColorById(const QString &ASenderId) const
{
	if (!FSenderColors.isEmpty())
		return FSenderColors.at(qHash(ASenderId) % FSenderColors.count());
	else
		return QString(SenderColors[qHash(ASenderId) % SenderColorsCount]);
}

QTextDocumentFragment SimpleMessageStyle::selection(QWidget *AWidget) const
{
	StyleViewer *view = qobject_cast<StyleViewer *>(AWidget);
	return view!=NULL ? view->textCursor().selection() : QTextDocumentFragment();
}

QTextCharFormat SimpleMessageStyle::textFormatAt(QWidget *AWidget, const QPoint &APosition) const
{
	StyleViewer *view = qobject_cast<StyleViewer *>(AWidget);
	return view!=NULL ? view->cursorForPosition(APosition).charFormat() : QTextCharFormat();
}

QTextDocumentFragment SimpleMessageStyle::textFragmentAt(QWidget *AWidget, const QPoint &APosition) const
{
	StyleViewer *view = qobject_cast<StyleViewer *>(AWidget);
	if (view)
	{
		QTextCursor cursor = view->cursorForPosition(APosition);
		for (QTextBlock::iterator it = cursor.block().begin(); !it.atEnd(); ++it)
		{
			if (it.fragment().contains(cursor.position()))
			{
				cursor.setPosition(it.fragment().position());
				cursor.movePosition(QTextCursor::NextCharacter,QTextCursor::KeepAnchor,it.fragment().length());
				return cursor.selection();
			}
		}
	}
	return QTextDocumentFragment();
}

bool SimpleMessageStyle::changeOptions(QWidget *AWidget, const IMessageStyleOptions &AOptions, bool AClear)
{
	if (MessageListView *list = qobject_cast<MessageListView *>(AWidget))
	{
		if (AOptions.styleId!=styleId())
			return false;
		if (AClear)
			list->clearMessages();
		list->setStyleOptions(AOptions);
		emit optionsChanged(list,AOptions,AClear);
		return true;
	}
	StyleViewer *view = qobject_cast<StyleViewer *>(AWidget);
	if (view && AOptions.styleId==styleId())
	{
		bool isNewView = !FWidgetStatus.contains(view);
		if (AClear || isNewView)
		{
			WidgetStatus &wstatus = FWidgetStatus[view];
			wstatus.lastKind = -1;
			wstatus.lastId = QString();
			wstatus.lastTime = QDateTime();
			wstatus.scrollStarted = false;
			wstatus.stickToBottom = true;
			wstatus.settingScroll = false;
			wstatus.content.clear();
			wstatus.options = AOptions.extended;

			if (isNewView)
			{
				view->installEventFilter(this);
				connect(view,SIGNAL(anchorClicked(const QUrl &)),SLOT(onStyleWidgetLinkClicked(const QUrl &)));
				connect(view,SIGNAL(destroyed(QObject *)),SLOT(onStyleWidgetDestroyed(QObject *)));

				// The document keeps growing after the history is shown when
				// inline images are loaded asynchronously. Follow that growth
				// while the user is still at the end of the view.
				QPointer<StyleViewer> viewGuard = view;
				connect(view->document()->documentLayout(),&QAbstractTextDocumentLayout::documentSizeChanged,
					this,[this,viewGuard]() { keepViewAtBottom(viewGuard.data()); });
				connect(view->verticalScrollBar(),&QScrollBar::valueChanged,
					this,[this,viewGuard](int AValue) { trackViewScroll(viewGuard.data(),AValue); });

				emit widgetAdded(view);
			}

			QString html = makeStyleTemplate();
			fillStyleKeywords(html,AOptions);
			view->setHtml(html);

			QTextCursor cursor(view->document());
			cursor.movePosition(QTextCursor::End);
			wstatus.contentStartPosition = cursor.position();
		}
		else
		{
			FWidgetStatus[view].lastKind = -1;
		}

		setVariant(view, AOptions.extended.value(MSO_VARIANT).toString());

		int fontSize = AOptions.extended.value(MSO_FONT_SIZE).toInt();
		QString fontFamily = AOptions.extended.value(MSO_FONT_FAMILY).toString();

		QFont font = view->document()->defaultFont();
		if (fontSize > 0)
			font.setPointSize(fontSize);
		if (!fontFamily.isEmpty())
			font.setFamily(fontFamily);
		view->document()->setDefaultFont(font);

		emit optionsChanged(view,AOptions,AClear);
		return true;
	}
	else if (view == NULL)
	{
		REPORT_ERROR("Failed to change simple style options: Invalid style view");
	}
	return false;
}

bool SimpleMessageStyle::appendContent(QWidget *AWidget, const QString &AHtml, const IMessageStyleContentOptions &AOptions)
{
	StyleViewer *view = qobject_cast<StyleViewer *>(AWidget);
	if (view)
	{
		WidgetStatus &wstatus = FWidgetStatus[AWidget];
		bool scrollAtEnd = wstatus.stickToBottom && !AOptions.noScroll;

		QTextCursor cursor(view->document());
		// The context manager owns the copyable body ranges of the document
		// (see IMessageDocumentContextManager); without it the styles still
		// render fine, there is just no plain-text copy bookkeeping.
		IMessageDocumentContextManager *contextManager = documentContextManager();

		int maxMessages = Options::node(OPV_MESSAGES_MAXMESSAGESINWINDOW).value().toInt();
		if (maxMessages>0 && wstatus.content.count()>maxMessages+10)
		{
			int scrollMax = view->verticalScrollBar()->maximum();

			int removeSize = 0;
			while(wstatus.content.count() > maxMessages)
				removeSize += wstatus.content.takeFirst().size;

			// MessageWidgets owns the boundary metadata for feature plugins.
			// Invalidate contexts for the whole messages being trimmed before the
			// QTextDocument adjusts their QTextCursor positions.
			if (contextManager)
				contextManager->removeMessageContextsInRange(view->document(), wstatus.contentStartPosition, removeSize);

			cursor.setPosition(wstatus.contentStartPosition);
			cursor.setPosition(wstatus.contentStartPosition+removeSize,QTextCursor::KeepAnchor);
			cursor.removeSelectedText();

			if (!scrollAtEnd)
			{
				int newScrollPos = qMax(view->verticalScrollBar()->sliderPosition()-(scrollMax-view->verticalScrollBar()->maximum()),0);
				// This is a programmatic adjustment to keep the view at the
				// same place; it must not look like the user scrolled away.
				wstatus.settingScroll = true;
				view->verticalScrollBar()->setSliderPosition(newScrollPos);
				wstatus.settingScroll = false;
			}
		}
		cursor.movePosition(QTextCursor::End);

		QString content = makeContentTemplate(AOptions,wstatus);
		fillContentKeywords(content,AOptions,wstatus);
		QString messageHtml = prepareMessage(AHtml,AOptions);
		messageHtml = processStyleContent(AWidget, messageHtml, AOptions);
		QString marksHtml = processContentSlots(AWidget, content, AOptions);

		ContentItem item;
		int startPos = cursor.position();
		// The body is bounded by transient marker characters: the whole content
		// must be parsed in a single insertion (the templates are table-based
		// and splitting it would break the frames that the correction patches
		// measure), and right after the insertion the markers are resolved to a
		// registered range and removed. Nothing invisible is left in the
		// document, so no font coverage can paint it (the permanent U+FFF9
		// bounds showed as glyph boxes on Windows).
		const bool transientBounds = AOptions.kind == IMessageStyleContentOptions::KindMessage && contextManager;
		if (transientBounds)
			messageHtml = QString(SMS_MESSAGE_BODY_START) + messageHtml + QString(SMS_MESSAGE_BODY_END);
		messageHtml += marksHtml;
		content.replace(MessagePlaceholder, messageHtml);
		cursor.insertHtml(content);
		if (transientBounds)
			registerMessageBounds(view->document(), contextManager, startPos, cursor.position());
		item.size = cursor.position()-startPos;

		if (scrollAtEnd)
			keepViewAtBottom(view);

		wstatus.lastKind = AOptions.kind;
		wstatus.lastId = AOptions.senderId;
		wstatus.lastTime = AOptions.time;
		wstatus.content.append(item);

		emit contentAppended(AWidget,AHtml,AOptions);
		return true;
	}
	else
	{
		REPORT_ERROR("Failed to simple style append content: Invalid view");
	}
	return false;
}

QMap<QString, QVariant> SimpleMessageStyle::infoValues() const
{
	return FInfo;
}

QList<QString> SimpleMessageStyle::variants() const
{
	return FVariants;
}

QList<QString> SimpleMessageStyle::styleVariants(const QString &AStylePath)
{
	QList<QString> files;
	if (!AStylePath.isEmpty())
	{
		QDir dir(AStylePath+"/Variants");
		files = dir.entryList(QStringList("*.css"),QDir::Files,QDir::Name);
		for (int i=0; i<files.count();i++)
			files[i].chop(4);
	}
	else
	{
		REPORT_ERROR("Failed to get simple style variants: Style path is empty");
	}
	return files;
}

QMap<QString, QVariant> SimpleMessageStyle::styleInfo(const QString &AStylePath)
{
	QMap<QString, QVariant> info;

	QFile file(AStylePath+"/Info.plist");
	if (!AStylePath.isEmpty() && file.open(QFile::ReadOnly))
	{
		QString xmlError;
		QDomDocument doc;
		if (setDomContent(doc,&file,true,&xmlError))
		{
			QDomElement elem = doc.documentElement().firstChildElement("dict").firstChildElement("key");
			while (!elem.isNull())
			{
				QString key = elem.text();
				if (!key.isEmpty())
				{
					elem = elem.nextSiblingElement();
					if (elem.tagName() == "string")
						info.insert(key,elem.text());
					else if (elem.tagName() == "integer")
						info.insert(key,elem.text().toInt());
					else if (elem.tagName() == "true")
						info.insert(key,true);
					else if (elem.tagName() == "false")
						info.insert(key,false);
				}
				elem = elem.nextSiblingElement("key");
			}
		}
		else
		{
			LOG_ERROR(QString("Failed to load simple style info from file content: %1").arg(xmlError));
		}
	}
	else if (!AStylePath.isEmpty())
	{
		LOG_ERROR(QString("Failed to load simple style info from file: %1").arg(file.errorString()));
	}
	else
	{
		REPORT_ERROR("Failed to get simple style info: Style path is empty");
	}
	return info;
}

void SimpleMessageStyle::initStyleSettings()
{
	FCombineConsecutive = !FInfo.value(MSIV_DISABLE_COMBINE_CONSECUTIVE,false).toBool();
	FAllowCustomBackground = !FInfo.value(MSIV_DISABLE_CUSTOM_BACKGROUND,false).toBool();
}

void SimpleMessageStyle::loadTemplates()
{
	FIn_ContentHTML =      loadFileData(FStylePath+"/Incoming/Content.html",QString());
	FIn_NextContentHTML =  loadFileData(FStylePath+"/Incoming/NextContent.html",FIn_ContentHTML);

	FOut_ContentHTML =     loadFileData(FStylePath+"/Outgoing/Content.html",FIn_ContentHTML);
	FOut_NextContentHTML = loadFileData(FStylePath+"/Outgoing/NextContent.html",FOut_ContentHTML);

	FTopicHTML =           loadFileData(FStylePath+"/Topic.html",QString());
	FStatusHTML =          loadFileData(FStylePath+"/Status.html",FIn_ContentHTML);
	FMeCommandHTML =       loadFileData(FStylePath+"/MeCommand.html",QString());
}

void SimpleMessageStyle::loadSenderColors()
{
	QFile colors(FStylePath+"/Incoming/SenderColors.txt");
	if (colors.open(QFile::ReadOnly))
		FSenderColors = QString::fromUtf8(colors.readAll()).split(':',Qt::SkipEmptyParts);
}

QString SimpleMessageStyle::loadFileData(const QString &AFileName, const QString &DefValue) const
{
	QFile file(AFileName);
	if (file.open(QFile::ReadOnly))
	{
		QByteArray html = file.readAll();
		return QString::fromUtf8(html.data(),html.size());
	}
	else if (file.exists())
	{
		LOG_ERROR(QString("Failed to load simple style data from file=%1: %2").arg(AFileName,file.errorString()));
	}
	return DefValue;
}

QString SimpleMessageStyle::makeStyleTemplate() const
{
	QString htmlFileName = FStylePath+"/Template.html";
	if (!QFile::exists(htmlFileName))
		htmlFileName =FSharedPath+"/Template.html";
	return loadFileData(htmlFileName,QString());;
}

void SimpleMessageStyle::fillStyleKeywords(QString &AHtml, const IMessageStyleOptions &AOptions) const
{
	QString background;
	if (FAllowCustomBackground)
	{
		if (!AOptions.extended.value(MSO_BG_IMAGE_FILE).toString().isEmpty())
		{
			background.append("background-image: url('%1'); ");
			background = background.arg(QUrl::fromLocalFile(AOptions.extended.value(MSO_BG_IMAGE_FILE).toString()).toString());
		}
		if (!AOptions.extended.value(MSO_BG_COLOR).toString().isEmpty())
		{
			background.append(QString("background-color: %1; ").arg(AOptions.extended.value(MSO_BG_COLOR).toString()));
		}
	}
	AHtml.replace("%bodyBackground%", background);
}

void SimpleMessageStyle::setVariant(StyleViewer *AView, const QString &AVariant)
{
	AView->document()->setDefaultStyleSheet(variantStyleSheet(AVariant));
}

QString SimpleMessageStyle::variantStyleSheet(const QString &AVariant) const
{
	QString variantName = !FVariants.contains(AVariant) ? FInfo.value(MSIV_DEFAULT_VARIANT,"main").toString() : AVariant;
	QString variantFile = QString("Variants/%1.css").arg(variantName);
	return loadFileData(FStylePath+"/"+variantFile,QString());
}

QTextDocument *SimpleMessageStyle::renderMessageDocument(const QString &AHtml,
	const IMessageStyleContentOptions &AOptions,
	const QMap<QString, QVariant> &AStyleOptions,
	const IMessageStyleContentOptions *APrevious,
	QWidget *AHost, int AWidth,
	int *ABodyStart, int *ABodyEnd)
{
	// The same template/CSS machinery as appendContent(), but the result is a
	// standalone document owned by one chat row instead of a fragment of the
	// shared view. No body-bound markers are needed: the row is the identity,
	// and copy ranges will be taken from the row (step 4 of the plan).
	QTextDocument *document = new QTextDocument;
	// QTextBrowser loads file:// images through its own resource provider;
	// a standalone document painted by the delegate has none, so provide
	// local image resources (cached previews) explicitly.
	document->setResourceProvider([](const QUrl &AUrl) -> QVariant {
		if (!AUrl.isLocalFile())
			return QVariant();
		static QHash<QString, QImage> images;
		const QString path = AUrl.toLocalFile();
		auto it = images.constFind(path);
		if (it != images.constEnd())
			return QVariant(it.value());
		const QImage image(path);
		if (image.isNull())
			return QVariant();
		if (images.size() > 256)
			images.clear();
		images.insert(path,image);
		return QVariant(image);
	});
	document->setDefaultStyleSheet(variantStyleSheet(AStyleOptions.value(MSO_VARIANT).toString()));
	QFont font = document->defaultFont();
	const int fontSize = AStyleOptions.value(MSO_FONT_SIZE).toInt();
	const QString fontFamily = AStyleOptions.value(MSO_FONT_FAMILY).toString();
	if (fontSize>0)
		font.setPointSize(fontSize);
	if (!fontFamily.isEmpty())
		font.setFamily(fontFamily);
	document->setDefaultFont(font);
	if (AWidth>0)
		// textWidth is the full layout width; Qt subtracts documentMargin on
		// both sides when it lays out the content (same as the classic view).
		document->setTextWidth(qMax<qreal>(1,AWidth));

	WidgetStatus wstatus;
	wstatus.lastKind = APrevious!=nullptr ? APrevious->kind : -1;
	wstatus.lastId = APrevious!=nullptr ? APrevious->senderId : QString();
	wstatus.lastTime = APrevious!=nullptr ? APrevious->time : QDateTime();
	wstatus.options = AStyleOptions;
	wstatus.contentStartPosition = 0;

	QString content = makeContentTemplate(AOptions,wstatus);
	fillContentKeywords(content,AOptions,wstatus);
	QString messageHtml = prepareMessage(AHtml,AOptions);
	messageHtml = processStyleContent(AHost,messageHtml,AOptions);
	const QString marksHtml = processContentSlots(AHost,content,AOptions);
	// Bound the copyable body with transient characters only while inserting:
	// they are resolved to a range and removed right away, so nothing
	// invisible is left in the document.
	const bool boundBody = ABodyStart!=nullptr && ABodyEnd!=nullptr;
	const QString startMark = QString(SMS_MESSAGE_BODY_START);
	const QString endMark = QString(SMS_MESSAGE_BODY_END);
	if (boundBody)
		messageHtml = startMark+messageHtml+endMark;
	messageHtml += marksHtml;
	content.replace(MessagePlaceholder,messageHtml);

	QTextCursor cursor(document);
	const int fromPos = cursor.position();
	cursor.insertHtml(content);
	const int toPos = cursor.position();
	if (boundBody)
	{
		QTextCursor startFound = document->find(startMark,fromPos);
		if (!startFound.isNull() && startFound.selectionStart()<toPos)
		{
			const int start = startFound.selectionStart();
			int end = -1;
			QTextCursor endFound = document->find(endMark,start+1);
			while (!endFound.isNull() && endFound.selectionStart()<toPos)
			{
				end = endFound.selectionStart();
				endFound = document->find(endMark,endFound.selectionEnd());
			}
			if (end>start)
			{
				QTextCursor edit(document);
				edit.setPosition(end);
				edit.setPosition(end+1,QTextCursor::KeepAnchor);
				edit.removeSelectedText();
				edit.setPosition(start);
				edit.setPosition(start+1,QTextCursor::KeepAnchor);
				edit.removeSelectedText();
				*ABodyStart = start;
				*ABodyEnd = end-1;
			}
		}
	}
	alignRowMarks(document);
	return document;
}

QWidget *SimpleMessageStyle::createMessageListWidget(const IMessageStyleOptions &AOptions, QWidget *AParent)
{
	MessageListView *view = new MessageListView(this,AOptions,AParent);
	FListWidgets.append(view);
	connect(view,&MessageListView::messageUrlClicked,this,
		[this,view](const QUrl &AUrl) { emit urlClicked(view,AUrl); });
	connect(view,&QObject::destroyed,this,[this,view]() { FListWidgets.removeAll(view); });
	return view;
}

bool SimpleMessageStyle::appendMessageToList(QWidget *AWidget, const QString &AHtml,
	const IMessageStyleContentOptions &AOptions)
{
	MessageListView *view = qobject_cast<MessageListView *>(AWidget);
	if (view==nullptr || AHtml.isEmpty())
		return false;
	view->appendMessage(AHtml,AOptions);
	// Keep the contentAppended contract: feature plugins observe new content
	// through it (currently they mostly need a QTextBrowser and skip the
	// per-message view, which is expected in this experimental step).
	emit contentAppended(AWidget,AHtml,AOptions);
	return true;
}

bool SimpleMessageStyle::appendCorrectionToList(QWidget *AWidget, const QString &AReplaceId,
	const QString &AHtml, const IMessageStyleContentOptions &AOptions)
{
	MessageListView *view = qobject_cast<MessageListView *>(AWidget);
	if (view==nullptr || AReplaceId.isEmpty() || AHtml.isEmpty())
		return false;
	if (!view->replaceMessage(AReplaceId,AHtml,AOptions))
		return false;
	emit contentAppended(AWidget,AHtml,AOptions);
	return true;
}

void SimpleMessageStyle::clearMessageList(QWidget *AWidget)
{
	MessageListView *view = qobject_cast<MessageListView *>(AWidget);
	if (view!=nullptr)
		view->clearMessages();
}

QTextDocumentFragment SimpleMessageStyle::messageListSelection(QWidget *AWidget) const
{
	MessageListView *view = qobject_cast<MessageListView *>(AWidget);
	if (view==nullptr || view->selectionModel()==nullptr)
		return QTextDocumentFragment();

	// Character-level mouse selection inside the row documents is preferred;
	// otherwise fall back to the raw bodies of whole selected rows.
	const QString selected = view->selectedText();
	if (!selected.isEmpty())
		return QTextDocumentFragment::fromPlainText(selected);

	QString html;
	const QModelIndexList rows = view->selectionModel()->selectedRows();
	for (const QModelIndex &index : rows)
		html += index.data(MessageListModel::HtmlRole).toString();
	return QTextDocumentFragment::fromHtml(html);
}

QTextCharFormat SimpleMessageStyle::messageListFormatAt(QWidget *AWidget, const QPoint &APosition) const
{
	MessageListView *view = qobject_cast<MessageListView *>(AWidget);
	if (view==nullptr)
		return QTextCharFormat();
	int row = -1, pos = 0;
	if (!view->documentPositionAt(APosition,row,pos))
		return QTextCharFormat();
	QTextDocument *doc = view->documentForMessage(
		view->messageModel()->index(row,0).data(MessageListModel::IdRole).toString());
	if (doc==nullptr)
		return QTextCharFormat();
	QTextCursor cursor(doc);
	cursor.setPosition(qMin(pos,qMax(0,doc->characterCount()-1)));
	return cursor.charFormat();
}

QTextDocumentFragment SimpleMessageStyle::messageListFragmentAt(QWidget *AWidget, const QPoint &APosition) const
{
	MessageListView *view = qobject_cast<MessageListView *>(AWidget);
	if (view==nullptr)
		return QTextDocumentFragment();
	int row = -1, pos = 0;
	if (!view->documentPositionAt(APosition,row,pos))
		return QTextDocumentFragment();
	QTextDocument *doc = view->documentForMessage(
		view->messageModel()->index(row,0).data(MessageListModel::IdRole).toString());
	if (doc==nullptr)
		return QTextDocumentFragment();
	QTextCursor cursor(doc);
	cursor.setPosition(qMin(pos,qMax(0,doc->characterCount()-1)));
	for (QTextBlock::iterator it=cursor.block().begin(); !it.atEnd(); ++it)
	{
		const QTextFragment fragment = it.fragment();
		if (fragment.contains(cursor.position()))
		{
			cursor.setPosition(fragment.position());
			cursor.setPosition(fragment.position()+fragment.length(),QTextCursor::KeepAnchor);
			return cursor.selection();
		}
	}
	return QTextDocumentFragment();
}

bool SimpleMessageStyle::isConsecutive(const IMessageStyleContentOptions &AOptions, const WidgetStatus &AStatus) const
{
	if (!FCombineConsecutive)
		return false;

	if (AOptions.kind != IMessageStyleContentOptions::KindMessage)
		return false;
	if (AOptions.senderId.isEmpty())
		return false;

	// History entries are read "per message" by the user, so the Special
	// variant keeps a timestamp on every such message instead of merging it
	// into the block of consecutive ones.
	if (AOptions.type & IMessageStyleContentOptions::TypeHistory
		&& AStatus.options.value(MSO_VARIANT).toString() == "Special")
		return false;

	if (AStatus.lastKind != AOptions.kind)
		return false;
	if (AStatus.lastId != AOptions.senderId)
		return false;
	if (AStatus.lastTime.secsTo(AOptions.time) > CONSECUTIVE_TIMEOUT)
		return false;

	return true;
}

QString SimpleMessageStyle::makeContentTemplate(const IMessageStyleContentOptions &AOptions, const WidgetStatus &AStatus) const
{
	QString html;
	if (AOptions.kind==IMessageStyleContentOptions::KindTopic && !FTopicHTML.isEmpty())
	{
		html = FTopicHTML;
	}
	else if (AOptions.kind==IMessageStyleContentOptions::KindStatus && !FStatusHTML.isEmpty())
	{
		html = FStatusHTML;
	}
	else if (AOptions.kind==IMessageStyleContentOptions::KindMeCommand && (!FMeCommandHTML.isEmpty() || !FStatusHTML.isEmpty()))
	{
		html = !FMeCommandHTML.isEmpty() ? FMeCommandHTML : FStatusHTML;
	}
	else
	{
		bool consecutive = isConsecutive(AOptions,AStatus);
		if (AOptions.direction == IMessageStyleContentOptions::DirectionIn)
			html = consecutive ? FIn_NextContentHTML : FIn_ContentHTML;
		else
			html = consecutive ? FOut_NextContentHTML : FOut_ContentHTML;
	}
	return html;
}

void SimpleMessageStyle::fillContentKeywords(QString &AHtml, const IMessageStyleContentOptions &AOptions, const WidgetStatus &AStatus) const
{
	bool isDirectionIn = AOptions.direction == IMessageStyleContentOptions::DirectionIn;

	QStringList messageClasses;
	if (isConsecutive(AOptions,AStatus))
		messageClasses << MSMC_CONSECUTIVE;

	if (AOptions.kind==IMessageStyleContentOptions::KindMeCommand)
		messageClasses << (!FMeCommandHTML.isEmpty() ? MSMC_MECOMMAND : MSMC_STATUS);
	else if (AOptions.kind == IMessageStyleContentOptions::KindStatus)
		messageClasses << MSMC_STATUS;
	else
		messageClasses << MSMC_MESSAGE;
	
	if (isDirectionIn)
		messageClasses << MSMC_INCOMING;
	else
		messageClasses << MSMC_OUTGOING;
	
	if (AOptions.type & IMessageStyleContentOptions::TypeGroupchat)
		messageClasses << MSMC_GROUPCHAT;
	if (AOptions.type & IMessageStyleContentOptions::TypeHistory)
		messageClasses << MSMC_HISTORY;
	if (AOptions.type & IMessageStyleContentOptions::TypeEvent)
		messageClasses << MSMC_EVENT;
	if (AOptions.type & IMessageStyleContentOptions::TypeMention)
		messageClasses << MSMC_MENTION;
	if (AOptions.type & IMessageStyleContentOptions::TypeNotification)
		messageClasses << MSMC_NOTIFICATION;

	QString messageStatus;
	if (AOptions.status == IMessageStyleContentOptions::StatusOnline)
		messageStatus = MSSK_ONLINE;
	else if (AOptions.status == IMessageStyleContentOptions::StatusOffline)
		messageStatus = MSSK_OFFLINE;
	else if (AOptions.status == IMessageStyleContentOptions::StatusAway)
		messageStatus = MSSK_AWAY;
	else if (AOptions.status == IMessageStyleContentOptions::StatusAwayMessage)
		messageStatus = MSSK_AWAY_MESSAGE;
	else if (AOptions.status == IMessageStyleContentOptions::StatusReturnAway)
		messageStatus = MSSK_RETURN_AWAY;
	else if (AOptions.status == IMessageStyleContentOptions::StatusIdle)
		messageStatus = MSSK_IDLE;
	else if (AOptions.status == IMessageStyleContentOptions::StatusReturnIdle)
		messageStatus = MSSK_RETURN_IDLE;
	else if (AOptions.status == IMessageStyleContentOptions::StatusDateSeparator)
		messageStatus = MSSK_DATE_SEPARATOR;
	else if (AOptions.status == IMessageStyleContentOptions::StatusJoined)
		messageStatus = MSSK_CONTACT_JOINED;
	else if (AOptions.status == IMessageStyleContentOptions::StatusLeft)
		messageStatus = MSSK_CONTACT_LEFT;
	else if (AOptions.status == IMessageStyleContentOptions::StatusError)
		messageStatus = MSSK_ERROR;
	else if (AOptions.status == IMessageStyleContentOptions::StatusTimeout)
		messageStatus = MSSK_TIMED_OUT;
	else if (AOptions.status == IMessageStyleContentOptions::StatusEncryption)
		messageStatus = MSSK_ENCRYPTION;
	else if (AOptions.status == IMessageStyleContentOptions::StatusFileTransferBegan)
		messageStatus = MSSK_FILETRANSFER_BEGAN;
	else if (AOptions.status == IMessageStyleContentOptions::StatusFileTransferComplete)
		messageStatus = MSSK_FILETRANSFER_COMPLETE;
	if (!messageStatus.isEmpty())
		messageClasses << messageStatus;

	AHtml.replace("%messageClasses%", messageClasses.join(" "));

	AHtml.replace("%senderStatusIcon%",AOptions.senderIcon);
	AHtml.replace("%shortTime%", AOptions.time.toString(tr("hh:mm")).toHtmlEscaped());

	QString avatar = AOptions.senderAvatar;
	if (!QFile::exists(avatar))
	{
		avatar = FStylePath+(isDirectionIn ? "/Incoming/buddy_icon.png" : "/Outgoing/buddy_icon.png");
		if (!isDirectionIn && !QFile::exists(avatar))
			avatar = FStylePath+"/Incoming/buddy_icon.png";
		if (!QFile::exists(avatar))
			avatar = FSharedPath+"/buddy_icon.png";
	}
	AHtml.replace("%userIconPath%",avatar);

	QString timeFormat = !AOptions.timeFormat.isEmpty() ? AOptions.timeFormat : tr("hh:mm:ss");
	QString time = AOptions.time.toString(timeFormat).toHtmlEscaped();
	AHtml.replace("%time%", time);

	QString senderColor = AOptions.senderColor;
	if (senderColor.isEmpty())
	{
		if (isDirectionIn)
			senderColor = AStatus.options.value(MSO_CONTACT_COLOR).toString();
		else
			senderColor = AStatus.options.value(MSO_SELF_COLOR).toString();
	}
	AHtml.replace("%senderColor%",senderColor);

	AHtml.replace("%sender%",AOptions.senderName);
	AHtml.replace("%senderScreenName%", QString());
	AHtml.replace("%textbackgroundcolor%",!AOptions.textBGColor.isEmpty() ? AOptions.textBGColor : "inherit");
}

QString SimpleMessageStyle::processStyleContent(QWidget *AWidget, const QString &AHtml, const IMessageStyleContentOptions &AOptions)
{
	if (!FMessageWidgets)
		return AHtml;

	QString modifiedHtml = AHtml;
	QMultiMap<int, IMessageStyleHandler *> handlers = FMessageWidgets->styleHandlers();
	for (QMultiMap<int, IMessageStyleHandler *>::const_iterator it = handlers.constBegin(); it != handlers.constEnd(); ++it)
	{
		it.value()->messageStyleContentInsert(it.key(), AWidget, AHtml, modifiedHtml, AOptions);
	}
	return modifiedHtml;
}

QString SimpleMessageStyle::processContentSlots(QWidget *AWidget, QString &AHtml, const IMessageStyleContentOptions &AOptions)
{
	// Fills the %contentSlot:<name>% placeholders of the content template with the
	// fragments contributed by the style handlers. The reserved "marks" slot is
	// always requested: when the template has no such placeholder its fragments are
	// returned to be appended to the message body (invisible anchors only).
	QString bodyTail;
	if (!FMessageWidgets)
		return bodyTail;

	static const QRegularExpression slotRx("%contentSlot:([A-Za-z0-9_-]+)%");

	QList<QString> slotNames;
	QRegularExpressionMatchIterator matchIt = slotRx.globalMatch(AHtml);
	while (matchIt.hasNext())
	{
		QString name = matchIt.next().captured(1);
		if (!slotNames.contains(name))
			slotNames.append(name);
	}
	if (!slotNames.contains(MSM_CONTENT_SLOT_MARKS))
		slotNames.append(MSM_CONTENT_SLOT_MARKS);

	QMultiMap<int, IMessageStyleHandler *> handlers = FMessageWidgets->styleHandlers();
	for (QList<QString>::const_iterator nameIt = slotNames.constBegin(); nameIt != slotNames.constEnd(); ++nameIt)
	{
		const QString slotName = *nameIt;
		const QString placeholder = QString("%contentSlot:%1%").arg(slotName);
		const bool inTemplate = AHtml.contains(placeholder);

		QStringList parts;
		for (QMultiMap<int, IMessageStyleHandler *>::const_iterator it = handlers.constBegin(); it != handlers.constEnd(); ++it)
		{
			QString part = it.value()->messageStyleContentSlot(it.key(), AWidget, slotName, inTemplate, AOptions);
			if (!part.isEmpty())
				parts.append(part);
		}

		QString joined = parts.join(QString());
		// In the per-message view the glyphs carry no text locators: wrap the
		// whole run in an href so the renderer can find and align it.
		if (slotName==MSM_CONTENT_SLOT_MARKS && !joined.isEmpty()
			&& qobject_cast<IMessageViewDocumentProvider *>(AWidget)!=nullptr)
			joined = QStringLiteral("<a href=\"vacuum:marks\">")+joined+QStringLiteral("</a>");

		if (inTemplate)
			AHtml.replace(placeholder,joined);
		else if (slotName == MSM_CONTENT_SLOT_MARKS)
			bodyTail = joined;
	}

	// Never leak a placeholder of an unknown slot into the document.
	AHtml.remove(slotRx);
	return bodyTail;
}

QString SimpleMessageStyle::prepareMessage(const QString &AHtml, const IMessageStyleContentOptions &AOptions) const
{
	if (AOptions.kind==IMessageStyleContentOptions::KindMeCommand && FMeCommandHTML.isEmpty())
	{
		QTextDocument doc;
		doc.setHtml(AHtml);
		QTextCursor cursor(&doc);
		cursor.insertHtml(QString("<i>*&nbsp;%1</i>&nbsp;").arg(AOptions.senderName));
		return TextManager::getDocumentBody(doc);
	}
	else if (AOptions.kind == IMessageStyleContentOptions::KindMessage)
	{
		return markQuotedLines(markAddresses(AHtml));
	}
	return AHtml;
}

QString SimpleMessageStyle::markQuotedLines(const QString &AHtml) const
{
	static const QRegularExpression brRegexp("<br\\s*/?>",QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression tagsRegexp("<[^>]*>");
	static const QRegularExpression leadingTagsRegexp("^((?:<[^>]*>)*)");
	static const QRegularExpression trailingTagsRegexp("((?:<[^>]*>)*)$");

	// AHtml is a complete QTextDocument dumped by TextManager::getDocumentBody,
	// so isolate its body: otherwise the first line is polluted by the <head>
	// style text and its leading '>' is never detected. The document wrapper is
	// kept intact so that fonts and other styles are preserved.
	QString prefix;
	QString suffix;
	QString body;
	splitHtmlBody(AHtml,prefix,body,suffix);

	QStringList lines = body.split(brRegexp);
	for (int i=0; i<lines.count(); i++)
	{
		QString text = lines.at(i);
		text.remove(tagsRegexp);
		text.replace("&nbsp;"," ");
		text.replace("&gt;",">");
		text.replace("&lt;","<");
		text.replace("&amp;","&");

		if (text.trimmed().startsWith('>'))
		{
			QString line = lines.at(i);
			QString leadingTags = leadingTagsRegexp.match(line).captured(1);
			QString trailingTags = trailingTagsRegexp.match(line).captured(1);
			QString content = line.mid(leadingTags.length(),line.length()-leadingTags.length()-trailingTags.length());
			lines[i] = leadingTags + QString("<span class=\"%1\">").arg(MSMC_QUOTE) + content + "</span>" + trailingTags;
		}
	}

	return prefix + lines.join("<br />") + suffix;
}

QString SimpleMessageStyle::markAddresses(const QString &AHtml) const
{
	static const QRegularExpression tagsRegexp("<[^>]*>");
	static const QRegularExpression addressRegexp(
		"((?<![A-Za-z0-9_.-])@[A-Za-z0-9_]+(?:[.\\-][A-Za-z0-9_]+)*(?:@[A-Za-z0-9_]+(?:[.\\-][A-Za-z0-9_]+)*)?)");

	QString prefix;
	QString suffix;
	QString body;
	splitHtmlBody(AHtml,prefix,body,suffix);

	// Wrap '@nickname' / '@nickname@server' addresses that appear in the text.
	// The body is walked tag by tag so that tags and their attributes (for
	// example <a href="mailto:user@server">) are never modified.
	QString result;
	int pos = 0;
	QRegularExpressionMatchIterator it = tagsRegexp.globalMatch(body);
	while (it.hasNext())
	{
		QRegularExpressionMatch match = it.next();
		QString text = body.mid(pos,match.capturedStart()-pos);
		text.replace(addressRegexp,QString("<span class=\"%1\">\\1</span>").arg(MSMC_ADDRESS));
		result += text + match.captured();
		pos = match.capturedEnd();
	}
	QString text = body.mid(pos);
	text.replace(addressRegexp,QString("<span class=\"%1\">\\1</span>").arg(MSMC_ADDRESS));
	result += text;

	return prefix + result + suffix;
}

bool SimpleMessageStyle::eventFilter(QObject *AWatched, QEvent *AEvent)
{
	if (AEvent->type() == QEvent::Resize)
	{
		StyleViewer *view = qobject_cast<StyleViewer *>(AWatched);
		if (FWidgetStatus.contains(view))
		{
			WidgetStatus &wstatus = FWidgetStatus[view];
			if (!wstatus.scrollStarted && view->verticalScrollBar()->sliderPosition()==view->verticalScrollBar()->maximum())
			{
				wstatus.scrollStarted = true;
				FScrollTimer.start();
			}
		}
	}
	return QObject::eventFilter(AWatched,AEvent);
}

void SimpleMessageStyle::keepViewAtBottom(StyleViewer *AView)
{
	if (AView==NULL || !FWidgetStatus.contains(AView))
		return;

	WidgetStatus &wstatus = FWidgetStatus[AView];
	if (!wstatus.stickToBottom)
		return;

	wstatus.settingScroll = true;
	AView->verticalScrollBar()->setSliderPosition(AView->verticalScrollBar()->maximum());
	wstatus.settingScroll = false;
}

void SimpleMessageStyle::trackViewScroll(StyleViewer *AView, int AValue)
{
	if (AView==NULL || !FWidgetStatus.contains(AView))
		return;

	WidgetStatus &wstatus = FWidgetStatus[AView];
	if (wstatus.settingScroll)
		return;

	wstatus.stickToBottom = (AValue >= AView->verticalScrollBar()->maximum());
}

void SimpleMessageStyle::onScrollAfterResize()
{
	for (QMap<QWidget*,WidgetStatus>::iterator it = FWidgetStatus.begin(); it!= FWidgetStatus.end(); ++it)
	{
		if (it->scrollStarted)
		{
			StyleViewer *view = qobject_cast<StyleViewer *>(it.key());
			if (view!=NULL)
				keepViewAtBottom(view);
			it->scrollStarted = false;
		}
	}
}

void SimpleMessageStyle::onStyleWidgetLinkClicked(const QUrl &AUrl)
{
	StyleViewer *view = qobject_cast<StyleViewer *>(sender());
	emit urlClicked(view,AUrl);
}

void SimpleMessageStyle::onStyleWidgetDestroyed(QObject *AObject)
{
	FWidgetStatus.remove((QWidget *)AObject);
	emit widgetRemoved((QWidget *)AObject);
}

void SimpleMessageStyle::onStyleWidgetAdded(IMessageStyle *AStyle, QWidget *AWidget)
{
	if (AStyle!=this && FWidgetStatus.contains(AWidget))
	{
		AWidget->removeEventFilter(this);
		FWidgetStatus.remove(AWidget);
		emit widgetRemoved(AWidget);
	}
}
