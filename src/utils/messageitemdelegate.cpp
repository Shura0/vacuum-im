#include "messageitemdelegate.h"

#include <QPainter>
#include <QStyle>
#include <QStyleOptionViewItem>

static const int MaxCachedDocuments = 128;

MessageItemDelegate::MessageItemDelegate(QObject *AParent) : QStyledItemDelegate(AParent)
{
}

MessageItemDelegate::~MessageItemDelegate()
{
	invalidateAll();
}

void MessageItemDelegate::setRenderer(Renderer ARenderer)
{
	FRenderer = ARenderer;
	invalidateAll();
}

void MessageItemDelegate::setDocumentWidth(int AWidth)
{
	// No invalidateAll(): CacheEntry already keys on width, so existing
	// documents are replaced by documentFor() on demand as sizeHint/paint
	// run during layout. Mass invalidation during resize causes layout churn.
	FWidth = AWidth;
}

int MessageItemDelegate::documentWidth() const
{
	return FWidth;
}

void MessageItemDelegate::attachModel(MessageListModel *AModel)
{
	if (AModel==nullptr)
		return;
	// Collect the ids before the rows disappear, then drop those documents.
	connect(AModel,&QAbstractItemModel::rowsAboutToBeRemoved,this,
		[this,AModel](const QModelIndex &, int AFirst, int ALast) {
			FRemovedIds.clear();
			for (int row=AFirst; row<=ALast; row++)
			{
				const QString id = AModel->index(row,0).data(MessageListModel::IdRole).toString();
				if (!id.isEmpty())
					FRemovedIds.append(id);
			}
		});
	connect(AModel,&QAbstractItemModel::rowsRemoved,this,[this]() {
		for (const QString &id : FRemovedIds)
			invalidateMessage(id);
		FRemovedIds.clear();
	});
	connect(AModel,&QAbstractItemModel::modelReset,this,[this]() { invalidateAll(); });
}

QTextDocument *MessageItemDelegate::documentFor(const QModelIndex &AIndex, int AWidth) const
{
	if (!AIndex.isValid() || !FRenderer)
		return nullptr;

	// A fixed width set by the view wins over the style option's rect width:
	// sizeHint() and paint() must lay out at the same width or the row keeps
	// a height computed from an earlier narrow width.
	const int width = FWidth>0 ? FWidth : AWidth;
	const QString id = AIndex.data(MessageListModel::IdRole).toString();
	if (id.isEmpty() || width<=0)
		return nullptr;

	const quint64 revision = AIndex.data(MessageListModel::RevisionRole).toULongLong();
	CacheEntry entry = FCache.value(id);
	if (entry.document!=nullptr && entry.width==width && entry.revision==revision)
		return entry.document;

	if (entry.document!=nullptr)
	{
		delete entry.document;
		entry.document = nullptr;
	}
	else if (FOrder.size()>=MaxCachedDocuments)
	{
		// Simple bounded eviction: the view only needs the visible rows.
		const QString oldest = FOrder.takeFirst();
		const CacheEntry evicted = FCache.take(oldest);
		delete evicted.document;
	}
	FOrder.removeAll(id);

	const QString html = AIndex.data(MessageListModel::HtmlRole).toString();
	const IMessageStyleContentOptions options =
		AIndex.data(MessageListModel::OptionsRole).value<IMessageStyleContentOptions>();
	const IMessageStyleContentOptions *previous = nullptr;
	if (AIndex.row()>0 && AIndex.data(MessageListModel::ConsecutiveRole).toBool())
	{
		const MessageListModel *list = qobject_cast<const MessageListModel *>(AIndex.model());
		if (list!=nullptr)
			previous = list->optionsAt(AIndex.row()-1);
	}
	entry.bodyStart = entry.bodyEnd = 0;
	entry.document = FRenderer(html,options,previous,width,&entry.bodyStart,&entry.bodyEnd);
	entry.width = width;
	entry.revision = revision;
	FCache.insert(id,entry);
	if (!FOrder.contains(id))
		FOrder.append(id);
	return entry.document;
}

QSize MessageItemDelegate::sizeHint(const QStyleOptionViewItem &AOption, const QModelIndex &AIndex) const
{
	QTextDocument *doc = documentFor(AIndex,AOption.rect.width());
	if (doc==nullptr)
		return QStyledItemDelegate::sizeHint(AOption,AIndex);
	return doc->size().toSize()+QSize(2,2);
}

void MessageItemDelegate::paint(QPainter *APainter, const QStyleOptionViewItem &AOption, const QModelIndex &AIndex) const
{
	// Do not delegate to QStyledItemDelegate: it paints a blue hover highlight
	// on every row the mouse passes over. Only an actual selection gets a
	// subtle neutral background.
	if (AOption.state & QStyle::State_Selected)
	{
		APainter->save();
		APainter->fillRect(AOption.rect,QColor(0xdc,0xdc,0xdc));
		APainter->restore();
	}
	QTextDocument *doc = documentFor(AIndex,AOption.rect.width());
	if (doc==nullptr)
		return;
	APainter->save();
	APainter->translate(AOption.rect.topLeft());
	doc->drawContents(APainter,QRectF(QPointF(0,0),AOption.rect.size()));
	APainter->restore();
}

QTextDocument *MessageItemDelegate::cachedDocument(const QString &AId) const
{
	return FCache.value(AId).document;
}

bool MessageItemDelegate::bodyRange(const QString &AId, int &AStart, int &AEnd) const
{
	const CacheEntry entry = FCache.value(AId);
	if (entry.document==nullptr || entry.bodyEnd<=entry.bodyStart)
		return false;
	AStart = entry.bodyStart;
	AEnd = entry.bodyEnd;
	return true;
}

void MessageItemDelegate::invalidateMessage(const QString &AId)
{
	const CacheEntry entry = FCache.take(AId);
	delete entry.document;
	FOrder.removeAll(AId);
}

void MessageItemDelegate::invalidateAll()
{
	for (CacheEntry &entry : FCache)
		delete entry.document;
	FCache.clear();
	FOrder.clear();
}
