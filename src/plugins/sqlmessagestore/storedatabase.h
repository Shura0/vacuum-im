#ifndef STOREDATABASE_H
#define STOREDATABASE_H

#include <QHash>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <interfaces/imessagestore.h>

class QTimer;

// The SQLite core of the sqlmessagestore plugin. The database lives in the
// profile root (messages.db) and keeps one row per message with the decrypted
// plaintext body.
//
// Schema v1:
//   message(id, account, contact, resource, direction, msg_type, server_time,
//           local_time, subject, body, thread_id, stanza_id, server_id,
//           replaces_stanza_id, replaces_server_id, encryption, sender_device,
//           source, hidden, added)
//     UNIQUE (account, contact, stanza_id)  WHERE stanza_id <> ''
//     UNIQUE (account, contact, server_id)  WHERE server_id <> ''
//     INDEX  (account, contact, hidden, server_time, id)
//   mam_range(id, account, archive_jid, with_jid, from_id, from_time,
//             to_id, to_time, from_end)
//     INDEX  (account, archive_jid, with_jid, to_time)
// Later versions: v2 added payload_key, v3 added edit_time, v4 added is_note
// (the status lines and call notes ride in the collection body).
//
// The partial unique indexes collapse the live copy, the carbon copy and the
// MAM replay of the same stanza into one row (INSERT OR IGNORE); corrections
// hide the replaced rows instead of deleting them.
class StoreDatabase : public QObject
{
	Q_OBJECT;
public:
	StoreDatabase(QObject *AParent = NULL);
	~StoreDatabase();
	bool open(const QString &AFilePath);
	void close();
	bool isReady() const;
	bool fts5Available() const;

	qint64 insertMessage(const IMessageStoreRecord &ARecord);
	// One transaction for the whole batch; correction chains are normalized
	// once at the end instead of after every single insert.
	int insertMessagesBatch(const QList<IMessageStoreRecord> &ARecords);
	bool hasMessages(const Jid &AStreamJid, const Jid &AContactJid);
	QList<IMessageStoreRecord> loadMessages(const Jid &AStreamJid, const Jid &AContactJid,
		const QDateTime &ABefore, int ACount);
	QList<IMessageStoreRecord> loadMessagesRange(const Jid &AStreamJid, const Jid &AContactJid,
		const QDateTime &AFrom, const QDateTime &ATo, Qt::SortOrder AOrder, int AMaxItems,
		const QString &AText = QString());
	// FTS5 search (with a LIKE fallback) over the same conversation window.
	QList<IMessageStoreRecord> searchByLike(const Jid &AStreamJid, const Jid &AContactJid,
		const QDateTime &AFrom, const QDateTime &ATo, Qt::SortOrder AOrder, int AMaxItems, const QString &AText);
	static QString ftsQuery(const QString &AText);
	// Deletes the visible and hidden rows of the conversation window (the
	// whole conversation when the bounds are invalid) together with its MAM
	// coverage ranges.
	bool removeMessagesRange(const Jid &AStreamJid, const Jid &AContactJid,
		const QDateTime &AFrom, const QDateTime &ATo, const QString &AThreadId = QString());
	IMessageStoreRecord findMessage(const Jid &AStreamJid, const QString &AId);
	// The same lookup restricted to one conversation; a null AContactJid keeps
	// the account-wide behaviour for content-addressed ids (payload hashes).
	IMessageStoreRecord findMessage(const Jid &AStreamJid, const Jid &AContactJid, const QString &AId);
	IMessageStoreRecord findMessageByTime(const Jid &AStreamJid, const Jid &AContactJid, qint64 AServerSeconds);
	QList<IMessageStoreRange> loadRanges(const Jid &AStreamJid, const Jid &AWith);
	// True when the disjoint ranges of the conversation cover the whole window.
	bool isCovered(const Jid &AStreamJid, const Jid &AWith,
		const QDateTime &AFrom, const QDateTime &ATo) const;
	// Oldest visible row of the conversation, invalid when there are none.
	QDateTime oldestMessageTime(const Jid &AStreamJid, const Jid &AWith);
	// Drops messages and coverage ranges older than the given number of days
	// and compacts the database. Zero disables retention; returns row count.
	int applyRetention(int ADays);
	bool saveRange(const IMessageStoreRange &ARange);
	// Coverage accumulation: an archive answer is folded into a per-conversation
	// window in memory and written out in one batch later, so a full archive
	// download does not merge the range table once per message.
	void trackRange(const IMessageStoreRecord &ARecord);
	void flushRanges();

	void beginBatch();
	void endBatch();
signals:
	void readyChanged(bool AReady);
protected:
	bool createSchema();
	bool detectFts5();
	static IMessageStoreRecord recordFromQuery(const QSqlQuery &AQuery);
private:
	QSqlDatabase database() const;
private slots:
	void onRangesTimer();
private:
	QString FConnection;
	bool FReady;
	bool FFts5;
	int FBatchDepth;
	QHash<QString, IMessageStoreRange> FPendingRanges;
	QTimer *FRangesTimer;
	void ensureVisibleCorrections();
};

#endif // STOREDATABASE_H
