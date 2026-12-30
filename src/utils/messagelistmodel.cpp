#include "messagelistmodel.h"

#include <QVector>

MessageListModel::MessageListModel(QObject *AParent) : QAbstractListModel(AParent)
{
}

int MessageListModel::rowCount(const QModelIndex &AParent) const
{
	return AParent.isValid() ? 0 : FRows.count();
}

QVariant MessageListModel::data(const QModelIndex &AIndex, int ARole) const
{
	if (!AIndex.isValid() || AIndex.row()<0 || AIndex.row()>=FRows.count())
		return QVariant();

	const Row &row = FRows.at(AIndex.row());
	switch (ARole)
	{
	case IdRole:
		return row.id;
	case HtmlRole:
		return row.html;
	case OptionsRole:
		return QVariant::fromValue(row.options);
	case RevisionRole:
		return row.revision;
	case ConsecutiveRole:
		if (AIndex.row()==0 || row.options.kind!=IMessageStyleContentOptions::KindMessage)
			return false;
		{
			const IMessageStyleContentOptions &prev = FRows.at(AIndex.row()-1).options;
			return prev.kind==row.options.kind
				&& prev.senderId==row.options.senderId
				&& prev.direction==row.options.direction
				&& qAbs(prev.time.secsTo(row.options.time))<=2*60;
		}
	default:
		return QVariant();
	}
}

QHash<int, QByteArray> MessageListModel::roleNames() const
{
	QHash<int, QByteArray> names = QAbstractListModel::roleNames();
	names.insert(IdRole,"messageId");
	names.insert(HtmlRole,"html");
	names.insert(OptionsRole,"options");
	names.insert(ConsecutiveRole,"consecutive");
	names.insert(RevisionRole,"revision");
	return names;
}

void MessageListModel::appendMessage(const QString &AId, const QString &AHtml,
	const IMessageStyleContentOptions &AOptions)
{
	Row row;
	row.id = AId;
	if (!AOptions.replacesMessageId.isEmpty() && AOptions.replacesMessageId!=AId)
		row.previousIds.append(AOptions.replacesMessageId);
	row.html = AHtml;
	row.options = AOptions;
	row.revision = FNextRevision++;
	const int at = FRows.count();
	beginInsertRows(QModelIndex(),at,at);
	FRows.append(row);
	endInsertRows();
}

void MessageListModel::replaceMessage(const QString &AId, const QString &AHtml,
	const IMessageStyleContentOptions &AOptions)
{
	const int rowIndex = rowForId(AId);
	if (rowIndex<0)
		return;
	Row &row = FRows[rowIndex];
	row.html = AHtml;
	row.options = AOptions;
	row.revision = FNextRevision++;
	const QModelIndex index = this->index(rowIndex);
	emit dataChanged(index,index,QVector<int>() << HtmlRole << OptionsRole
		<< ConsecutiveRole << RevisionRole);
}

void MessageListModel::replaceWithCorrection(const QString &AId, const QString &AHtml,
	const IMessageStyleContentOptions &AOptions)
{
	const int rowIndex = rowForId(AId);
	if (rowIndex<0)
		return;
	Row &row = FRows[rowIndex];
	IMessageStyleContentOptions merged = row.options;
	if (AOptions.time.isValid())
		merged.time = row.options.time.isValid() ? row.options.time : AOptions.time;
	if (!AOptions.messageId.isEmpty())
		merged.messageId = AOptions.messageId;
	merged.edited = true;
	if (AOptions.receiptState>0)
		merged.receiptState = AOptions.receiptState;
	if (AOptions.displayedState>0)
		merged.displayedState = AOptions.displayedState;

	if (!row.id.isEmpty() && !row.previousIds.contains(row.id))
		row.previousIds.append(row.id);
	row.id = merged.messageId;
	row.html = AHtml;
	row.options = merged;
	row.revision = FNextRevision++;
	const QModelIndex index = this->index(rowIndex);
	emit dataChanged(index,index,QVector<int>() << IdRole << HtmlRole << OptionsRole
		<< ConsecutiveRole << RevisionRole);
}

void MessageListModel::updateMessageMarks(const QString &AId, int AReceiptState, int ADisplayedState)
{
	const int rowIndex = rowForId(AId);
	if (rowIndex<0)
		return;
	Row &row = FRows[rowIndex];
	if (AReceiptState>=0)
		row.options.receiptState = AReceiptState;
	if (ADisplayedState>=0)
		row.options.displayedState = ADisplayedState;
	row.revision = FNextRevision++;
	const QModelIndex index = this->index(rowIndex);
	emit dataChanged(index,index,QVector<int>() << OptionsRole << RevisionRole);
}

void MessageListModel::removeMessage(const QString &AId)
{
	const int rowIndex = rowForId(AId);
	if (rowIndex<0)
		return;
	beginRemoveRows(QModelIndex(),rowIndex,rowIndex);
	FRows.removeAt(rowIndex);
	endRemoveRows();
}

void MessageListModel::trimTo(int AMaxRows)
{
	if (AMaxRows>=0 && FRows.count()>AMaxRows)
	{
		const int count = FRows.count()-AMaxRows;
		beginRemoveRows(QModelIndex(),0,count-1);
		FRows.remove(0,count);
		endRemoveRows();
	}
}

void MessageListModel::clear()
{
	if (FRows.isEmpty())
		return;
	beginResetModel();
	FRows.clear();
	endResetModel();
}

int MessageListModel::rowForId(const QString &AId) const
{
	for (int i=0; i<FRows.count(); i++)
		if (FRows.at(i).id==AId || FRows.at(i).previousIds.contains(AId))
			return i;
	return -1;
}

QString MessageListModel::idAt(int ARow) const
{
	return ARow>=0 && ARow<FRows.count() ? FRows.at(ARow).id : QString();
}

quint64 MessageListModel::revision(const QString &AId) const
{
	const int rowIndex = rowForId(AId);
	return rowIndex<0 ? 0 : FRows.at(rowIndex).revision;
}

const IMessageStyleContentOptions *MessageListModel::optionsAt(int ARow) const
{
	return ARow>=0 && ARow<FRows.count() ? &FRows.at(ARow).options : nullptr;
}
