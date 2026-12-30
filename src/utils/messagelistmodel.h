#ifndef MESSAGELISTMODEL_H
#define MESSAGELISTMODEL_H

#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QMetaType>
#include <QString>
#include <QVariant>
#include <interfaces/imessagestylemanager.h>
#include <utils/utilsexport.h>

// One row of a chat view. A row owns its identity: unlike the shared
// QTextDocument view, a correction replaces this row instead of moving text
// inside a document that other messages' marks point into.
class UTILS_EXPORT MessageListModel : public QAbstractListModel
{
	Q_OBJECT
public:
	enum Roles {
		IdRole = Qt::UserRole + 1,
		HtmlRole,
		OptionsRole,
		ConsecutiveRole,
		RevisionRole
	};

	struct Row
	{
		QString id;
		// Original id and superseded correction ids: successive corrections of
		// one message all reference the original id, while late marks and
		// reactions may reference any of the correction ids.
		QStringList previousIds;
		QString html;
		IMessageStyleContentOptions options;
		quint64 revision = 0;
	};

	explicit MessageListModel(QObject *AParent = nullptr);

	int rowCount(const QModelIndex &AParent = QModelIndex()) const override;
	QVariant data(const QModelIndex &AIndex, int ARole) const override;
	QHash<int, QByteArray> roleNames() const override;

	void appendMessage(const QString &AId, const QString &AHtml,
		const IMessageStyleContentOptions &AOptions);
	// A correction keeps the row (and its timestamp) and only bumps the
	// revision, so a delegate drops and re-renders just this document.
	void replaceMessage(const QString &AId, const QString &AHtml,
		const IMessageStyleContentOptions &AOptions);
	// Applies a live XEP-0308 correction: keeps the original timestamp and
	// identity fields while adopting the corrected body and stanza id.
	void replaceWithCorrection(const QString &AId, const QString &AHtml,
		const IMessageStyleContentOptions &AOptions);
	// Updates the store-owned mark flags of one row and bumps its revision so
	// the delegate re-renders it. Negative values keep the current state.
	void updateMessageMarks(const QString &AId, int AReceiptState, int ADisplayedState);
	void removeMessage(const QString &AId);
	// Removes the oldest rows; their documents die with them.
	void trimTo(int AMaxRows);
	void clear();

	int rowForId(const QString &AId) const;
	QString idAt(int ARow) const;
	quint64 revision(const QString &AId) const;
	const IMessageStyleContentOptions *optionsAt(int ARow) const;
private:
	QList<Row> FRows;
	quint64 FNextRevision = 1;
};

Q_DECLARE_METATYPE(IMessageStyleContentOptions)

#endif // MESSAGELISTMODEL_H
