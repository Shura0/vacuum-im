#include "storewriter.h"
#include "storedatabase.h"

#include <utils/logger.h>

StoreWriter::StoreWriter(QObject *AParent) : QObject(AParent)
{
	FStore = NULL;
}

StoreWriter::~StoreWriter()
{
	close();
}

void StoreWriter::open(const QString &AFilePath)
{
	if (FStore!=NULL)
		return;
	FStore = new StoreDatabase(this);
	if (!FStore->open(AFilePath))
	{
		REPORT_ERROR(QString("Failed to open the message store writer: %1").arg(AFilePath));
		delete FStore;
		FStore = NULL;
	}
}

void StoreWriter::writeBatch(const QList<IMessageStoreRecord> &ARecords)
{
	if (FStore==NULL)
	{
		emit batchWritten(0,ARecords.count(),QString("Message store writer is not open"));
		return;
	}
	const int stored = FStore->insertMessagesBatch(ARecords);
	emit batchWritten(stored,ARecords.count(),QString());
}

void StoreWriter::drain()
{
	// A blocking queued call posted after the write batches: by the time it is
	// executed in this thread all earlier batches have been committed, so the
	// caller may safely read them.
}

void StoreWriter::close()
{
	if (FStore!=NULL)
	{
		delete FStore;
		FStore = NULL;
	}
}
