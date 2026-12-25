#ifndef MESSAGEITEMDELEGATE_H
#define MESSAGEITEMDELEGATE_H

#include <QStyledItemDelegate>
#include <QHash>
#include <QList>
#include <QStringList>
#include <QTextDocument>
#include <functional>
#include "messagelistmodel.h"
#include <utils/utilsexport.h>

// Paints one chat message per view row. The document is owned by the row and
// cached by (message id, width, revision): a correction bumps the revision and
// re-renders only that row, trimming drops the row and its document together.
// No identity characters are placed into the text - the row is the identity.
class UTILS_EXPORT MessageItemDelegate : public QStyledItemDelegate
{
	Q_OBJECT
public:
	using Renderer = std::function<QTextDocument *(const QString &AHtml,
		const IMessageStyleContentOptions &AOptions,
		const IMessageStyleContentOptions *APrevious, int AWidth,
		int *ABodyStart, int *ABodyEnd)>;

	explicit MessageItemDelegate(QObject *AParent = nullptr);
	~MessageItemDelegate();

	void setRenderer(Renderer ARenderer);
	void setDocumentWidth(int AWidth);
	int documentWidth() const;
	// Keeps the document cache in sync with row removal and model resets.
	void attachModel(MessageListModel *AModel);

	QSize sizeHint(const QStyleOptionViewItem &AOption, const QModelIndex &AIndex) const override;
	void paint(QPainter *APainter, const QStyleOptionViewItem &AOption, const QModelIndex &AIndex) const override;

	// Returns the cached document, rendering it on a miss. Exposed for tests
	// and for plugins which need the document of a particular message.
	QTextDocument *documentFor(const QModelIndex &AIndex, int AWidth = 0) const;
	// Returns the already rendered document without checking the width: late
	// mark patches must not re-render (and discard their tab formats).
	QTextDocument *cachedDocument(const QString &AId) const;
	bool bodyRange(const QString &AId, int &AStart, int &AEnd) const;
	void invalidateMessage(const QString &AId);
	void invalidateAll();
private:
	struct CacheEntry
	{
		QTextDocument *document = nullptr;
		int width = 0;
		quint64 revision = 0;
		int bodyStart = 0;
		int bodyEnd = 0;
	};
private:
	Renderer FRenderer;
	int FWidth = 0;
	mutable QHash<QString, CacheEntry> FCache;
	mutable QList<QString> FOrder;
	QStringList FRemovedIds;
};

#endif // MESSAGEITEMDELEGATE_H
