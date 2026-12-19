#ifndef STOREWRITER_H
#define STOREWRITER_H

#include <QObject>
#include <QList>
#include <interfaces/imessagestore.h>

class StoreDatabase;

// Lives in its own thread with its own SQLite connection. The GUI thread only
// queues batches here; a blocking drain() is used when a read must see them.
class StoreWriter : public QObject
{
	Q_OBJECT;
public:
	StoreWriter(QObject *AParent = NULL);
	~StoreWriter();
public slots:
	void open(const QString &AFilePath);
	void writeBatch(const QList<IMessageStoreRecord> &ARecords);
	void drain();
	void close();
signals:
	void batchWritten(int AStored, int ATotal, const QString &AError);
private:
	StoreDatabase *FStore;
};

#endif // STOREWRITER_H
