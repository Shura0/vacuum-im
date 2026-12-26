#include "storedatabase.h"

#include <QSqlError>
#include <QSqlQuery>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <utils/logger.h>

#define STORE_SCHEMA_VERSION                    6

// Coverage windows further apart than this are not folded into one range row:
// a single row would claim messages the archive never delivered.
#define RANGES_FLUSH_MS                         2000
#define RANGES_GAP_SEC                          3600

static QString rowText(const QSqlQuery &AQuery, const QString &AName)
{
	return AQuery.value(AName).toString();
}

StoreDatabase::StoreDatabase(QObject *AParent) : QObject(AParent)
{
	// Qt keeps QSqlDatabase connections in a process-wide pool keyed by name, so
	// each instance needs a distinct connection name even though the plugin only
	// creates one in production.
	static int connectionCounter = 0;
	FConnection = QString("Vacuum.SqlMessageStore.%1").arg(connectionCounter++);
	FReady = false;
	FFts5 = false;
	FBatchDepth = 0;
	FRangesTimer = new QTimer(this);
	FRangesTimer->setSingleShot(true);
	connect(FRangesTimer,SIGNAL(timeout()),SLOT(onRangesTimer()));
}

StoreDatabase::~StoreDatabase()
{
	flushRanges();
	close();
}

bool StoreDatabase::open(const QString &AFilePath)
{
	if (FReady)
		return true;

	if (!QSqlDatabase::contains(FConnection))
	{
		{
			QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE",FConnection);
			db.setDatabaseName(AFilePath);
			if (!db.isValid())
			{
				REPORT_ERROR(QString("Failed to create message store database: %1").arg(db.lastError().driverText()));
				QSqlDatabase::removeDatabase(FConnection);
				return false;
			}
			if (!db.open())
			{
				REPORT_ERROR(QString("Failed to open message store database: %1").arg(db.lastError().driverText()));
				QSqlDatabase::removeDatabase(FConnection);
				return false;
			}

			QSqlQuery pragma(db);
			pragma.exec("PRAGMA journal_mode = WAL");
			pragma.exec("PRAGMA synchronous = NORMAL");
			pragma.exec("PRAGMA busy_timeout = 5000");

			// FTS5 support decides whether schema v5 creates the search index;
			// detect before the migration instead of after it.
			detectFts5();
			if (!createSchema())
			{
				db.close();
				QSqlDatabase::removeDatabase(FConnection);
				return false;
			}
		}
		if (!FReady)
			QSqlDatabase::removeDatabase(FConnection);
	}
	return FReady;
}

void StoreDatabase::close()
{
	if (QSqlDatabase::contains(FConnection))
	{
		{
			QSqlDatabase db = database();
			if (db.isOpen())
			{
				QSqlQuery(db).exec("PRAGMA wal_checkpoint(TRUNCATE)");
				db.close();
			}
		}
		QSqlDatabase::removeDatabase(FConnection);
	}
	if (FReady)
	{
		FReady = false;
		emit readyChanged(false);
	}
}

bool StoreDatabase::isReady() const
{
	return FReady;
}

bool StoreDatabase::fts5Available() const
{
	return FFts5;
}

QSqlDatabase StoreDatabase::database() const
{
	return QSqlDatabase::database(FConnection,false);
}

bool StoreDatabase::createSchema()
{
	QSqlDatabase db = database();
	QSqlQuery version(db);
	if (!version.exec("PRAGMA user_version") || !version.next())
	{
		REPORT_ERROR("Failed to read message store schema version");
		return false;
	}
	const int currentVersion = version.value(0).toInt();
	if (currentVersion > STORE_SCHEMA_VERSION)
	{
		REPORT_ERROR(QString("Message store schema version %1 is newer than supported %2")
			.arg(currentVersion).arg(STORE_SCHEMA_VERSION));
		return false;
	}

	QSqlQuery schema(db);
	if (currentVersion < 1)
	{
		if (!schema.exec(
			"CREATE TABLE IF NOT EXISTS message ("
			" id INTEGER PRIMARY KEY AUTOINCREMENT,"
			" account TEXT NOT NULL,"
			" contact TEXT NOT NULL,"
			" resource TEXT,"
			" direction INTEGER NOT NULL DEFAULT 0,"
			" msg_type INTEGER NOT NULL DEFAULT 0,"
			" server_time INTEGER NOT NULL,"
			" local_time INTEGER NOT NULL,"
			" edit_time INTEGER NOT NULL DEFAULT 0,"
			" subject TEXT,"
			" body TEXT,"
			" thread_id TEXT,"
			" stanza_id TEXT,"
			" server_id TEXT,"
			" payload_key TEXT,"
			" replaces_stanza_id TEXT,"
			" replaces_server_id TEXT,"
			" encryption INTEGER NOT NULL DEFAULT 0,"
			" sender_device INTEGER NOT NULL DEFAULT 0,"
			" source INTEGER NOT NULL DEFAULT 0,"
			" hidden INTEGER NOT NULL DEFAULT 0,"
			" is_note INTEGER NOT NULL DEFAULT 0,"
			" receipt_state INTEGER NOT NULL DEFAULT 0,"
			" receipt_time INTEGER NOT NULL DEFAULT 0,"
			" displayed_state INTEGER NOT NULL DEFAULT 0,"
			" displayed_time INTEGER NOT NULL DEFAULT 0,"
			" server_stanza_id TEXT,"
			" added INTEGER NOT NULL"
			")") ||
			!schema.exec("CREATE UNIQUE INDEX IF NOT EXISTS message_stanza_uidx ON message(account,contact,stanza_id) WHERE stanza_id IS NOT NULL AND stanza_id<>''") ||
			!schema.exec("CREATE UNIQUE INDEX IF NOT EXISTS message_server_uidx ON message(account,contact,server_id) WHERE server_id IS NOT NULL AND server_id<>''") ||
			!schema.exec("CREATE INDEX IF NOT EXISTS message_time_idx ON message(account,contact,hidden,server_time,id)") ||
			!schema.exec(
			"CREATE TABLE IF NOT EXISTS mam_range ("
			" id INTEGER PRIMARY KEY AUTOINCREMENT,"
			" account TEXT NOT NULL,"
			" archive_jid TEXT NOT NULL,"
			" with_jid TEXT NOT NULL,"
			" from_id TEXT NOT NULL DEFAULT '',"
			" from_time INTEGER NOT NULL DEFAULT 0,"
			" to_id TEXT NOT NULL DEFAULT '',"
			" to_time INTEGER NOT NULL DEFAULT 0,"
			" from_end INTEGER NOT NULL DEFAULT 0"
			")") ||
			!schema.exec("CREATE INDEX IF NOT EXISTS mam_range_lookup_idx ON mam_range(account,archive_jid,with_jid,to_time)"))
		{
			REPORT_ERROR(QString("Failed to create message store schema: %1").arg(schema.lastError().text()));
			return false;
		}
	}
	if (currentVersion == 1 || currentVersion == 2)
	{
		// v3: the time of the edit itself (before the row adopts the original
		// message timestamp) lets us pick the newest correction even when an
		// older one is replayed from MAM after a newer one arrived live.
		if (!schema.exec("ALTER TABLE message ADD COLUMN edit_time INTEGER NOT NULL DEFAULT 0"))
		{
			REPORT_ERROR(QString("Failed to migrate message store to v3: %1").arg(schema.lastError().text()));
			return false;
		}
	}
	if (currentVersion == 1)
	{
		// v2: the OMEMO payload hash, so archive copies that lost their ids can
		// still be matched to the stored plaintext of the same envelope.
		if (!schema.exec("ALTER TABLE message ADD COLUMN payload_key TEXT"))
		{
			REPORT_ERROR(QString("Failed to migrate message store to v2: %1").arg(schema.lastError().text()));
			return false;
		}
	}
	if (currentVersion < 4)
	{
		// v4: status lines and call notes are stored as rows flagged is_note.
		// The column presence is derived from PRAGMA table_info rather than
		// from the version stamp, and the ALTER shares one transaction with
		// its own stamp: a crash between the two must not leave a database
		// that refuses to open with "duplicate column name" on every start.
		QStringList columns;
		QSqlQuery tableInfo(db);
		if (tableInfo.exec("PRAGMA table_info(message)"))
			while (tableInfo.next())
				columns << tableInfo.value(1).toString();
		if (!columns.contains("is_note"))
		{
			if (!db.transaction() ||
				!schema.exec("ALTER TABLE message ADD COLUMN is_note INTEGER NOT NULL DEFAULT 0") ||
				!schema.exec(QString("PRAGMA user_version=%1").arg(STORE_SCHEMA_VERSION)) ||
				!db.commit())
			{
				db.rollback();
				REPORT_ERROR(QString("Failed to migrate message store to v4: %1").arg(schema.lastError().text()));
				return false;
			}
		}
	}
	// A database first opened on a build without FTS5 is still stamped v5, so
	// user_version alone cannot tell whether the index exists. Check the schema
	// itself and create/rebuild it whenever it is missing.
	bool ftsPresent = false;
	{
		QSqlQuery probe(db);
		if (probe.exec("SELECT 1 FROM sqlite_master WHERE type='table' AND name='message_fts'") && probe.next())
			ftsPresent = true;
	}
	if (FFts5 && (!ftsPresent || currentVersion < 5))
	{
		// v5: an external-content FTS5 index over the plaintext body. The
		// text is not duplicated; triggers keep the index in sync with inserts,
		// deletes and body rewrites. One transaction with the version stamp so
		// a crash cannot leave a half-created index behind.
		if (!db.transaction() ||
			!schema.exec("CREATE VIRTUAL TABLE IF NOT EXISTS message_fts USING fts5(body,"
				" content='message', content_rowid='id', tokenize='unicode61 remove_diacritics 2')") ||
			!schema.exec("CREATE TRIGGER IF NOT EXISTS message_fts_ai AFTER INSERT ON message BEGIN"
				" INSERT INTO message_fts(rowid,body) VALUES (new.id,new.body); END") ||
			!schema.exec("CREATE TRIGGER IF NOT EXISTS message_fts_ad AFTER DELETE ON message BEGIN"
				" INSERT INTO message_fts(message_fts,rowid,body) VALUES('delete',old.id,old.body); END") ||
			!schema.exec("CREATE TRIGGER IF NOT EXISTS message_fts_au AFTER UPDATE OF body ON message BEGIN"
				" INSERT INTO message_fts(message_fts,rowid,body) VALUES('delete',old.id,old.body);"
				" INSERT INTO message_fts(rowid,body) VALUES (new.id,new.body); END") ||
			!schema.exec("INSERT INTO message_fts(message_fts) VALUES('rebuild')") ||
			!schema.exec(QString("PRAGMA user_version=%1").arg(STORE_SCHEMA_VERSION)) ||
			!db.commit())
		{
			db.rollback();
			REPORT_ERROR(QString("Failed to migrate message store to v5: %1").arg(schema.lastError().text()));
			return false;
		}
	}
	if (currentVersion < 6)
	{
		// v6: the delivery/display marks move out of the per-plugin JSON files
		// into the message row, together with the server's XEP-0359 stanza id.
		// Derive the missing columns from PRAGMA table_info rather than from the
		// version stamp: ALTER on a column a partial migration already added
		// would fail on every subsequent start.
		QStringList columns;
		QSqlQuery tableInfo(db);
		if (tableInfo.exec("PRAGMA table_info(message)"))
			while (tableInfo.next())
				columns << tableInfo.value(1).toString();
		QList<QPair<QString,QString> > additions;
		additions << qMakePair(QStringLiteral("receipt_state"),
			QStringLiteral("ALTER TABLE message ADD COLUMN receipt_state INTEGER NOT NULL DEFAULT 0"));
		additions << qMakePair(QStringLiteral("receipt_time"),
			QStringLiteral("ALTER TABLE message ADD COLUMN receipt_time INTEGER NOT NULL DEFAULT 0"));
		additions << qMakePair(QStringLiteral("displayed_state"),
			QStringLiteral("ALTER TABLE message ADD COLUMN displayed_state INTEGER NOT NULL DEFAULT 0"));
		additions << qMakePair(QStringLiteral("displayed_time"),
			QStringLiteral("ALTER TABLE message ADD COLUMN displayed_time INTEGER NOT NULL DEFAULT 0"));
		additions << qMakePair(QStringLiteral("server_stanza_id"),
			QStringLiteral("ALTER TABLE message ADD COLUMN server_stanza_id TEXT"));
		bool needed = false;
		for (const QPair<QString,QString> &addition : additions)
			if (!columns.contains(addition.first))
				needed = true;
		if (needed)
		{
			if (!db.transaction())
			{
				REPORT_ERROR(QString("Failed to start the v6 message store migration: %1").arg(db.lastError().text()));
				return false;
			}
			for (const QPair<QString,QString> &addition : additions)
			{
				if (!columns.contains(addition.first) && !schema.exec(addition.second))
				{
					db.rollback();
					REPORT_ERROR(QString("Failed to migrate message store to v6: %1").arg(schema.lastError().text()));
					return false;
				}
			}
			if (!schema.exec(QString("PRAGMA user_version=%1").arg(STORE_SCHEMA_VERSION)) || !db.commit())
			{
				db.rollback();
				REPORT_ERROR(QString("Failed to stamp the v6 message store migration: %1").arg(schema.lastError().text()));
				return false;
			}
		}
	}
	if (!schema.exec(QString("PRAGMA user_version=%1").arg(STORE_SCHEMA_VERSION)))
	{
		REPORT_ERROR(QString("Failed to set message store schema version: %1").arg(schema.lastError().text()));
		return false;
	}

	// Idempotent on every open: recovery lookups by id alone (without the
	// contact) cannot use the (account,contact,id) dedup indexes.
	schema.exec("CREATE INDEX IF NOT EXISTS message_stanza_lookup_idx ON message(account,stanza_id)");
	schema.exec("CREATE INDEX IF NOT EXISTS message_server_lookup_idx ON message(account,server_id)");
	schema.exec("CREATE INDEX IF NOT EXISTS message_payload_lookup_idx ON message(account,payload_key)");

	// One-time data cleanups for databases written by earlier builds; they
	// scan the whole message table, so never repeat them on every open.
	if (!storeCleaned())
	{
		// Corrections were stored several times: live, MAM replays and successive
		// edit versions of the same target. First drop archive copies of a body we
		// already have live; then keep only the newest visible edit per target.
		schema.exec(
			"UPDATE message SET hidden=1 WHERE hidden=0 AND replaces_stanza_id<>'' AND source<>0"
			" AND EXISTS (SELECT 1 FROM message p WHERE p.hidden=0 AND p.account=message.account"
			"  AND p.contact=message.contact AND p.replaces_stanza_id=message.replaces_stanza_id"
			"  AND p.body=message.body AND p.source=0)");
		schema.exec(
			"UPDATE message SET hidden=1 WHERE hidden=0 AND replaces_stanza_id<>'' AND id NOT IN ("
			" SELECT MAX(id) FROM message WHERE hidden=0 AND replaces_stanza_id<>''"
			" GROUP BY account,contact,replaces_stanza_id)");
		// An archived OMEMO notice stored before the writer refused them: never content.
		purgeOmemoPlaceholders();
		// A plain MAM replay stored before this check existed: keep the earliest
		// copy (the live one) and hide later duplicates with the same content.
		schema.exec(
			"UPDATE message SET hidden=1 WHERE hidden=0 AND IFNULL(replaces_stanza_id,'')='' AND body<>''"
			" AND EXISTS (SELECT 1 FROM message p WHERE p.account=message.account"
			"  AND p.contact=message.contact AND p.direction=message.direction"
			"  AND p.body=message.body AND ABS(p.server_time-message.server_time)<=2"
			"  AND p.hidden=0 AND p.id<message.id)");
		// ...but a duplicate whose sibling knows the message was OMEMO must yield to it:
		// the mark of a served row is taken from the row itself, so keeping the
		// marker-less copy renders an encrypted message as the red open padlock.
		collapsePlainDuplicates();
		ensureVisibleCorrections();

		setStoreCleaned();
	}

	FReady = true;
	emit readyChanged(true);
	return true;
}

QString StoreDatabase::correctionRoot(const QString &AId, const QString &AAccount, const QString &AContact) const
{
	QString root = AId;
	QSet<QString> visited;   // a malformed chain with a cycle must not loop
	while (!visited.contains(root))
	{
		visited.insert(root);
		QSqlQuery query(database());
		query.prepare("SELECT IFNULL(replaces_stanza_id,'') FROM message"
			" WHERE account=:account AND contact=:contact AND stanza_id=:id"
			" ORDER BY id DESC LIMIT 1");
		query.bindValue(":account",AAccount);
		query.bindValue(":contact",AContact);
		query.bindValue(":id",root);
		if (!query.exec() || !query.next())
			break;
		const QString next = query.value(0).toString();
		if (next.isEmpty() || next==root)
			break;
		root = next;
	}
	return root;
}

void StoreDatabase::ensureVisibleCorrections()
{
	QSqlDatabase db = database();
	// Every edit chain must have exactly one visible row: the newest one. Group
	// by the ROOT of the chain, not by the literal <replace/> target: a second
	// edit can reference the previous edit (M <- C1 <- C2), which used to leave
	// two visible versions of one message.
	struct ChainGroup {
		QString account;
		QString contact;
		QString root;
		QStringList targets;
	};
	QSqlQuery targets(db);
	if (!targets.exec("SELECT DISTINCT account,contact,IFNULL(replaces_stanza_id,'') FROM message"
		" WHERE IFNULL(replaces_stanza_id,'')<>''"))
		return;
	QHash<QString,ChainGroup> groups;
	while (targets.next())
	{
		const QString account = targets.value(0).toString();
		const QString contact = targets.value(1).toString();
		const QString target = targets.value(2).toString();
		const QString root = correctionRoot(target,account,contact);
		const QString key = account+"|"+contact+"|"+root;
		ChainGroup &group = groups[key];
		group.account = account;
		group.contact = contact;
		group.root = root;
		if (!group.targets.contains(target))
			group.targets.append(target);
	}

	for (QHash<QString,ChainGroup>::const_iterator it=groups.constBegin(); it!=groups.constEnd(); ++it)
	{
		const ChainGroup &group = *it;
		QStringList ids = group.targets;
		if (!ids.contains(group.root))
			ids.append(group.root);
		QString marks;
		for (int i=0; i<ids.count(); i++)
			marks += i>0 ? ",?" : "?";
		const QString chainPredicate = "stanza_id IN ("+marks+") OR replaces_stanza_id IN ("+marks+")";

		// A chain can be fully hidden by a replay of an older edit; restore the
		// newest one by edit time (insertion order as the tie-break).
		QSqlQuery newest(db);
		newest.prepare("SELECT id FROM message WHERE account=? AND contact=? AND ("
			+chainPredicate+") ORDER BY (edit_time>0) DESC, edit_time DESC,"
			" (encryption>0) DESC, (source=0) DESC, id DESC LIMIT 1");
		newest.addBindValue(group.account);
		newest.addBindValue(group.contact);
		for (int i=0; i<ids.count(); i++) newest.addBindValue(ids.at(i));
		for (int i=0; i<ids.count(); i++) newest.addBindValue(ids.at(i));
		if (!newest.exec() || !newest.next())
			continue;
		const QVariant visibleId = newest.value(0);

		// Keep exactly one visible row per chain: the keeper alone is shown,
		// every other version of the message is hidden.
		QSqlQuery hideRivals(db);
		hideRivals.prepare("UPDATE message SET hidden=1 WHERE account=? AND contact=?"
			" AND hidden=0 AND id<>? AND ("+chainPredicate+")");
		hideRivals.addBindValue(group.account);
		hideRivals.addBindValue(group.contact);
		hideRivals.addBindValue(visibleId);
		for (int i=0; i<ids.count(); i++) hideRivals.addBindValue(ids.at(i));
		for (int i=0; i<ids.count(); i++) hideRivals.addBindValue(ids.at(i));
		hideRivals.exec();

		QSqlQuery show(db);
		show.prepare("UPDATE message SET hidden=0 WHERE id=:id");
		show.bindValue(":id",visibleId);
		show.exec();

		// The same message delivered from a second device carries a different
		// stanza id, so its original is not the literal <replace/> target and
		// survives as a second "first" message next to the correction. Hide
		// every visible plain row whose text/timestamp matches the original.
		QSqlQuery originalText(db);
		originalText.prepare("SELECT body,server_time FROM message WHERE account=:a AND contact=:c"
			" AND (stanza_id=:root OR server_id=:root) ORDER BY id ASC LIMIT 1");
		originalText.bindValue(":a",group.account);
		originalText.bindValue(":c",group.contact);
		originalText.bindValue(":root",group.root);
		if (!originalText.exec() || !originalText.next())
			continue;
		QSqlQuery hide(db);
		hide.prepare("UPDATE message SET hidden=1 WHERE hidden=0 AND account=:a AND contact=:c"
			" AND IFNULL(replaces_stanza_id,'')='' AND id<>:keep"
			" AND body=:body AND ABS(server_time-:time)<=2");
		hide.bindValue(":a",group.account);
		hide.bindValue(":c",group.contact);
		hide.bindValue(":keep",visibleId);
		hide.bindValue(":body",originalText.value(0));
		hide.bindValue(":time",originalText.value(1));
		hide.exec();
	}
}

bool StoreDatabase::isOmemoPlaceholder(const QString &ABody)
{
	if (ABody.startsWith(QStringLiteral("[OMEMO")))
		return true;
	QString body = ABody.trimmed();
	if (body.startsWith(QLatin1Char('[')) && body.endsWith(QLatin1Char(']')))
		body = body.mid(1, body.length() - 2).trimmed();
	if (body.endsWith(QLatin1Char('.')) || body.endsWith(QLatin1Char('!')))
		body.chop(1);
	const QString normalized = body.toLower();
	return normalized == QStringLiteral("this message is omemo encrypted")
		|| normalized.startsWith(QStringLiteral("i sent you an omemo encrypted message"));
}

// Rows stored before the writer started refusing them: another client's archived
// notice instead of the peer text. They are not content, and a visible one also
// takes the place of the real copy of that message.
void StoreDatabase::purgeOmemoPlaceholders()
{
	QSqlDatabase db = database();
	QSqlQuery candidates(db);
	if (!candidates.exec("SELECT id, body FROM message WHERE body LIKE '%OMEMO encrypted%'"))
		return;
	QList<qint64> doomed;
	while (candidates.next())
	{
		if (isOmemoPlaceholder(candidates.value(1).toString()))
			doomed.append(candidates.value(0).toLongLong());
	}
	if (doomed.isEmpty())
		return;

	QSqlQuery remove(db);
	remove.prepare("DELETE FROM message WHERE id=:id");
	for (const qint64 rowId : doomed)
	{
		remove.bindValue(":id",rowId);
		remove.exec();
	}
	LOG_INFO(QString("Message store: removed %1 archived OMEMO notice rows").arg(doomed.count()));
}

// One message delivered twice (the live stanza, its carbon, a MAM replay) is stored
// as two rows with the same text at the same second. The encryption mark of a served
// row comes from the row itself, while the copy folded in from the file archive
// carries no <omemo status> marker in its DOM. Keeping the earliest row then hid the
// informed copy, so a genuinely encrypted message was rendered with the red
// "not encrypted" open padlock. Group key is the same one insertMessage() uses to
// recognize a re-delivery, so unrelated identical texts are never collapsed.
void StoreDatabase::collapsePlainDuplicates()
{
	QSqlDatabase db = database();
	QSqlQuery groups(db);
	if (!groups.exec("SELECT DISTINCT m.account,m.contact,m.direction,m.body,m.server_time"
		" FROM message m WHERE m.hidden=0 AND m.encryption=0 AND m.body<>''"
		" AND IFNULL(m.replaces_stanza_id,'')=''"
		" AND EXISTS (SELECT 1 FROM message o WHERE o.account=m.account AND o.contact=m.contact"
		"   AND o.direction=m.direction AND o.body=m.body AND ABS(o.server_time-m.server_time)<=2"
		"   AND o.encryption>0)"))
		return;

	while (groups.next())
	{
		QSqlQuery keeper(db);
		keeper.prepare("SELECT id FROM message WHERE account=:a AND contact=:c AND direction=:d"
			" AND body=:b AND ABS(server_time-:t)<=2 AND encryption>0"
			" AND IFNULL(replaces_stanza_id,'')=''"
			" ORDER BY (source=0) DESC, id ASC LIMIT 1");
		keeper.bindValue(":a",groups.value(0));
		keeper.bindValue(":c",groups.value(1));
		keeper.bindValue(":d",groups.value(2));
		keeper.bindValue(":b",groups.value(3));
		keeper.bindValue(":t",groups.value(4));
		if (!keeper.exec() || !keeper.next())
			continue;
		const QVariant keeperId = keeper.value(0);

		QSqlQuery hide(db);
		hide.prepare("UPDATE message SET hidden=1 WHERE account=:a AND contact=:c AND direction=:d"
			" AND body=:b AND ABS(server_time-:t)<=2 AND id<>:keep AND hidden=0");
		hide.bindValue(":a",groups.value(0));
		hide.bindValue(":c",groups.value(1));
		hide.bindValue(":d",groups.value(2));
		hide.bindValue(":b",groups.value(3));
		hide.bindValue(":t",groups.value(4));
		hide.bindValue(":keep",keeperId);
		hide.exec();

		QSqlQuery show(db);
		show.prepare("UPDATE message SET hidden=0 WHERE id=:id");
		show.bindValue(":id",keeperId);
		show.exec();
	}
}

// A copy that knows the message was OMEMO must not lose to a copy that only knows
// the text: the store-served row carries no envelope and no <omemo status> marker of
// its own, its mark is rebuilt from these columns, so dropping the state renders an
// encrypted message as the red "not encrypted" open padlock.
void StoreDatabase::applyEncryptionInfo(qint64 ARowId, const IMessageStoreRecord &ARecord)
{
	if (ARecord.encryption <= IMessageStore::EncPlain)
		return;

	QSqlQuery upgrade(database());
	upgrade.prepare("UPDATE message SET encryption=:encryption, sender_device=:device,"
		" payload_key=:payload WHERE id=:id");
	upgrade.bindValue(":encryption",ARecord.encryption);
	upgrade.bindValue(":device",ARecord.senderDevice);
	upgrade.bindValue(":payload",ARecord.payloadKey);
	upgrade.bindValue(":id",ARowId);
	if (!upgrade.exec())
		LOG_ERROR(QString("Failed to store the OMEMO state of a re-delivered message: %1").arg(upgrade.lastError().text()));
}

// The same "informed copy wins" rule as above, for the delivery/display marks
// that used to live in side JSON files. MAX() keeps a late plain replay from
// downgrading a row whose receipt or displayed marker already arrived.
void StoreDatabase::applyMarkInfo(qint64 ARowId, const IMessageStoreRecord &ARecord)
{
	if (ARecord.receiptState<=0 && ARecord.displayedState<=0 && ARecord.serverStanzaId.isEmpty())
		return;
	QSqlQuery upgrade(database());
	upgrade.prepare("UPDATE message SET"
		" receipt_state=MAX(receipt_state,:receipt_state),"
		" receipt_time=CASE WHEN :receipt_state>receipt_state THEN :receipt_time ELSE receipt_time END,"
		" displayed_state=MAX(displayed_state,:displayed_state),"
		" displayed_time=CASE WHEN :displayed_state>displayed_state THEN :displayed_time ELSE displayed_time END,"
		" server_stanza_id=CASE WHEN :sid<>'' THEN :sid ELSE server_stanza_id END"
		" WHERE id=:id");
	upgrade.bindValue(":receipt_state",ARecord.receiptState);
	upgrade.bindValue(":receipt_time",ARecord.receiptTime);
	upgrade.bindValue(":displayed_state",ARecord.displayedState);
	upgrade.bindValue(":displayed_time",ARecord.displayedTime);
	upgrade.bindValue(":sid",ARecord.serverStanzaId);
	upgrade.bindValue(":id",ARowId);
	if (!upgrade.exec())
		LOG_ERROR(QString("Failed to store the marks of a re-delivered message: %1").arg(upgrade.lastError().text()));
}

bool StoreDatabase::legacyMarksMigrated() const
{
	QSqlQuery query(database());
	if (!query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS store_meta(key TEXT PRIMARY KEY, value TEXT)")))
		return false;
	if (!query.exec(QStringLiteral("SELECT value FROM store_meta WHERE key='legacy_marks_migrated'")))
		return false;
	return query.next();
}

void StoreDatabase::setLegacyMarksMigrated()
{
	QSqlQuery query(database());
	if (!query.exec(QStringLiteral("INSERT OR REPLACE INTO store_meta(key,value) VALUES('legacy_marks_migrated','1')")))
		LOG_WARNING(QString("Failed to mark legacy marks as migrated: %1").arg(query.lastError().text()));
}

bool StoreDatabase::storeCleaned() const
{
	QSqlQuery query(database());
	if (!query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS store_meta(key TEXT PRIMARY KEY, value TEXT)")))
		return false;
	if (!query.exec(QStringLiteral("SELECT value FROM store_meta WHERE key='store_cleaned'")))
		return false;
	return query.next();
}

void StoreDatabase::setStoreCleaned()
{
	QSqlQuery query(database());
	if (!query.exec(QStringLiteral("INSERT OR REPLACE INTO store_meta(key,value) VALUES('store_cleaned','1')")))
		LOG_WARNING(QString("Failed to mark store as cleaned: %1").arg(query.lastError().text()));
}

bool StoreDatabase::detectFts5()
{
	QSqlQuery probe(database());
	FFts5 = probe.exec("CREATE VIRTUAL TABLE IF NOT EXISTS vacuum_fts_probe USING fts5(x)") &&
		probe.exec("DROP TABLE vacuum_fts_probe");
	LOG_INFO(QString("Message store full-text search: FTS5 %1").arg(FFts5 ? "available" : "not available"));
	return FFts5;
}

qint64 StoreDatabase::insertMessage(const IMessageStoreRecord &ARecord)
{
	if (!FReady || !ARecord.streamJid.isValid() || !ARecord.contactJid.isValid())
		return -1;

	const QString account = ARecord.streamJid.bare();
	const QString contact = ARecord.contactJid.bare();
	QSqlDatabase db = database();

	// A correction delivered several times (live, MAM replay, another device)
	// has the same target and body under different stanza ids. If the body was
	// ever stored for this target - even as a now hidden older version - this
	// is a replay of what we already have, not a new edit.
	const bool isCorrection = !ARecord.replacesStanzaId.isEmpty() || !ARecord.replacesServerId.isEmpty();
	const qint64 incomingTime = ARecord.serverTime.toSecsSinceEpoch();

	// A MAM replay of a plain message arrives with a new server id but the same
	// body and timestamp: without a content check it is stored as a separate
	// "original" next to the correction that superseded the real one. Dino
	// deduplicates by content before applying corrections for the same reason.
	// Notes are exempt: repeated identical status lines are legitimate content.
	if (!isCorrection && !ARecord.isNote && !ARecord.body.isEmpty())
	{
		QSqlQuery replay(db);
		replay.prepare(
			"SELECT id, encryption FROM message WHERE account=:account AND contact=:contact"
			" AND direction=:direction AND body=:body AND ABS(server_time-:time)<=2"
			" ORDER BY (encryption>0) DESC, id ASC LIMIT 1");
		replay.bindValue(":account",account);
		replay.bindValue(":contact",contact);
		replay.bindValue(":direction",ARecord.directionIn ? 1 : 0);
		replay.bindValue(":body",ARecord.body);
		replay.bindValue(":time",incomingTime);
		if (replay.exec() && replay.next())
		{
			// the very same message already exists; MAM re-delivery. Keep the
			// encryption state of whichever copy knows it.
			if (ARecord.encryption > 0 && replay.value(1).toInt() == IMessageStore::EncPlain)
				applyEncryptionInfo(replay.value(0).toLongLong(),ARecord);
			applyMarkInfo(replay.value(0).toLongLong(),ARecord);
			return -1;
		}
	}

	if (isCorrection)
	{
		//The edit chain (the replaced message) plus the body identify this edit
		//exactly; the timestamp must not be part of the match, because the archive
		//copy of the same correction is stored with the time of its own collection
		//and would otherwise be taken for a new edit of the same message.
		QSqlQuery same(db);
		same.prepare(
			"SELECT id, encryption FROM message WHERE account=:account AND contact=:contact"
			" AND body=:body AND direction=:direction"
			" AND ((:rsid<>'' AND replaces_stanza_id=:rsid) OR (:srvid<>'' AND replaces_server_id=:srvid))"
			" ORDER BY (encryption>0) DESC, id ASC LIMIT 1");
		same.bindValue(":account",account);
		same.bindValue(":contact",contact);
		same.bindValue(":body",ARecord.body);
		same.bindValue(":direction",ARecord.directionIn ? 1 : 0);
		same.bindValue(":rsid",ARecord.replacesStanzaId);
		same.bindValue(":srvid",ARecord.replacesServerId);
		if (same.exec() && same.next())
		{
			//Keep the most informative copy: an archive row carries no OMEMO marker,
			//so a live correction of the same text upgrades it instead of being
			//dropped - otherwise the served row has no marker and the message is
			//rendered with the red "not encrypted" open padlock.
			if (ARecord.encryption > 0 && same.value(1).toInt() == IMessageStore::EncPlain)
				applyEncryptionInfo(same.value(0).toLongLong(),ARecord);
			applyMarkInfo(same.value(0).toLongLong(),ARecord);
			return -1; // the very same correction is already stored
		}
	}

	// A correction supersedes the visible copy of the replaced message and any
	// earlier correction of the same message, so the conversation keeps a
	// single visible version. The new row inherits the original timestamp: the
	// position in the conversation belongs to the message, not to the edit.
	qint64 serverTime = ARecord.serverTime.toSecsSinceEpoch();
	if (isCorrection)
	{
		// An edit may point at the previous edit instead of the original. Fold
		// the chain to its root so the timestamp and the hide both use the
		// original message, not the intermediate version.
		const QString chainRoot = ARecord.replacesStanzaId.isEmpty() ? QString()
			: correctionRoot(ARecord.replacesStanzaId,account,contact);
		QSqlQuery original(db);
		original.prepare(
			"SELECT MIN(server_time) FROM message WHERE account=:account AND contact=:contact"
			" AND ((:rsid<>'' AND (stanza_id=:rsid OR (:root<>'' AND stanza_id=:root)))"
			"   OR (:srvid<>'' AND server_id=:srvid))");
		original.bindValue(":account",account);
		original.bindValue(":contact",contact);
		original.bindValue(":rsid",ARecord.replacesStanzaId);
		original.bindValue(":root",chainRoot);
		original.bindValue(":srvid",ARecord.replacesServerId);
		if (original.exec() && original.next() && !original.value(0).isNull())
			serverTime = original.value(0).toLongLong();

		QSqlQuery replaces(db);
		replaces.prepare(
			"UPDATE message SET hidden=1 WHERE account=:account AND contact=:contact AND hidden=0"
			" AND ((:rsid<>'' AND (stanza_id=:rsid OR replaces_stanza_id=:rsid"
			"   OR (:root<>'' AND (stanza_id=:root OR replaces_stanza_id=:root))))"
			"   OR (:srvid<>'' AND (server_id=:srvid OR replaces_server_id=:srvid)))");
		replaces.bindValue(":account",account);
		replaces.bindValue(":contact",contact);
		replaces.bindValue(":rsid",ARecord.replacesStanzaId);
		replaces.bindValue(":root",chainRoot);
		replaces.bindValue(":srvid",ARecord.replacesServerId);
		if (!replaces.exec())
			LOG_ERROR(QString("Failed to hide the corrected message: %1").arg(replaces.lastError().text()));
	}

	QSqlQuery insert(db);
	insert.prepare(
		"INSERT OR IGNORE INTO message"
		" (account,contact,resource,direction,msg_type,server_time,local_time,edit_time,subject,body,thread_id,"
		"  stanza_id,server_id,payload_key,replaces_stanza_id,replaces_server_id,encryption,sender_device,source,hidden,is_note,"
		"  receipt_state,receipt_time,displayed_state,displayed_time,server_stanza_id,added)"
		" VALUES (:account,:contact,:resource,:direction,:msg_type,:server_time,:local_time,:edit_time,:subject,:body,:thread_id,"
		"  :stanza_id,:server_id,:payload_key,:replaces_stanza_id,:replaces_server_id,:encryption,:sender_device,:source,0,:is_note,"
		"  :receipt_state,:receipt_time,:displayed_state,:displayed_time,:server_stanza_id,:added)");
	insert.bindValue(":account",account);
	insert.bindValue(":contact",contact);
	insert.bindValue(":resource",ARecord.resource);
	insert.bindValue(":direction",ARecord.directionIn ? 1 : 0);
	insert.bindValue(":msg_type",ARecord.type);
	insert.bindValue(":server_time",serverTime);
	insert.bindValue(":local_time",ARecord.localTime.toSecsSinceEpoch());
	insert.bindValue(":edit_time",isCorrection ? ARecord.serverTime.toSecsSinceEpoch() : 0);
	insert.bindValue(":subject",ARecord.subject);
	insert.bindValue(":body",ARecord.body);
	insert.bindValue(":thread_id",ARecord.threadId);
	insert.bindValue(":stanza_id",ARecord.stanzaId);
	insert.bindValue(":server_id",ARecord.serverId);
	insert.bindValue(":payload_key",ARecord.payloadKey);
	insert.bindValue(":replaces_stanza_id",ARecord.replacesStanzaId);
	insert.bindValue(":replaces_server_id",ARecord.replacesServerId);
	insert.bindValue(":encryption",ARecord.encryption);
	insert.bindValue(":sender_device",ARecord.senderDevice);
	insert.bindValue(":source",ARecord.source);
	insert.bindValue(":is_note",ARecord.isNote ? 1 : 0);
	insert.bindValue(":receipt_state",ARecord.receiptState);
	insert.bindValue(":receipt_time",ARecord.receiptTime);
	insert.bindValue(":displayed_state",ARecord.displayedState);
	insert.bindValue(":displayed_time",ARecord.displayedTime);
	insert.bindValue(":server_stanza_id",ARecord.serverStanzaId);
	insert.bindValue(":added",QDateTime::currentDateTime().toSecsSinceEpoch());
	if (!insert.exec())
	{
		LOG_ERROR(QString("Failed to store message: %1").arg(insert.lastError().text()));
		return -1;
	}
	if (insert.numRowsAffected() <= 0)
		return -1; // the duplicate delivery of the known stanza, collapsed by the dedup index

	const qint64 rowId = insert.lastInsertId().toLongLong();

	// The copy of an already corrected message may arrive late (a live copy
	// after its MAM replay of the correction): hide it instead of resurrecting
	// the superseded version.
	if (!ARecord.stanzaId.isEmpty() || !ARecord.serverId.isEmpty())
	{
		QSqlQuery superseded(db);
		superseded.prepare(
			"UPDATE message SET hidden=1 WHERE id=:id AND EXISTS("
			" SELECT 1 FROM message m2 WHERE m2.account=:account AND m2.contact=:contact"
			"  AND ((:sid<>'' AND m2.replaces_stanza_id=:sid) OR (:eid<>'' AND m2.replaces_server_id=:eid)))");
		superseded.bindValue(":id",rowId);
		superseded.bindValue(":account",account);
		superseded.bindValue(":contact",contact);
		superseded.bindValue(":sid",ARecord.stanzaId);
		superseded.bindValue(":eid",ARecord.serverId);
		superseded.exec();
	}
	// Correction chains are normalized once per write batch by the caller;
	// running the full-table repair here would make every insert O(chains).
	// createSchema() still repairs chains left inconsistent by a crash.
	return rowId;
}

int StoreDatabase::insertMessagesBatch(const QList<IMessageStoreRecord> &ARecords)
{
	if (!FReady || ARecords.isEmpty())
		return 0;

	beginBatch();
	int inserted = 0;
	for (QList<IMessageStoreRecord>::const_iterator it=ARecords.constBegin(); it!=ARecords.constEnd(); ++it)
		if (insertMessage(*it) > 0)
			inserted++;
	ensureVisibleCorrections();
	endBatch();
	return inserted;
}

bool StoreDatabase::hasMessages(const Jid &AStreamJid, const Jid &AContactJid)
{
	if (!FReady || !AStreamJid.isValid() || !AContactJid.isValid())
		return false;
	QSqlQuery query(database());
	query.prepare("SELECT 1 FROM message WHERE account=:account AND contact=:contact LIMIT 1");
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AContactJid.bare());
	return query.exec() && query.next();
}

QList<IMessageStoreRecord> StoreDatabase::loadMessages(const Jid &AStreamJid, const Jid &AContactJid,
	const QDateTime &ABefore, int ACount)
{
	QList<IMessageStoreRecord> records;
	if (!FReady || !AStreamJid.isValid() || !AContactJid.isValid())
		return records;

	QSqlQuery query(database());
	QString sql = QString(
		"SELECT * FROM (SELECT id,account,contact,resource,direction,msg_type,server_time,local_time,subject,body,"
		" thread_id,stanza_id,server_id,payload_key,replaces_stanza_id,replaces_server_id,encryption,sender_device,source,hidden,is_note,"
		" receipt_state,receipt_time,displayed_state,displayed_time,server_stanza_id,added"
		" FROM message WHERE account=:account AND contact=:contact AND hidden=0 AND is_note=0");
	if (ABefore.isValid())
		sql.append(" AND server_time<=:before");
	sql.append(" ORDER BY server_time DESC, id DESC");
	if (ACount > 0)
		sql.append(QString(" LIMIT %1").arg(ACount));
	sql.append(") ORDER BY server_time ASC, id ASC");
	query.prepare(sql);
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AContactJid.bare());
	if (ABefore.isValid())
		query.bindValue(":before",ABefore.toSecsSinceEpoch());
	if (!query.exec())
	{
		LOG_ERROR(QString("Failed to load stored messages: %1").arg(query.lastError().text()));
		return records;
	}
	while (query.next())
		records.append(recordFromQuery(query));
	return records;
}

QList<IMessageStoreRecord> StoreDatabase::loadMessagesRange(const Jid &AStreamJid, const Jid &AContactJid,
	const QDateTime &AFrom, const QDateTime &ATo, Qt::SortOrder AOrder, int AMaxItems, const QString &AText)
{
	QList<IMessageStoreRecord> records;
	if (!FReady || !AStreamJid.isValid() || !AContactJid.isValid())
		return records;
	if (AText.isEmpty() || !FFts5)
		return searchByLike(AStreamJid,AContactJid,AFrom,ATo,AOrder,AMaxItems,AText);

	QString sql = QString(
		"SELECT * FROM (SELECT f.rowid AS id,m.account,m.contact,m.resource,m.direction,m.msg_type,"
		" m.server_time,m.local_time,m.subject,m.body,m.thread_id,m.stanza_id,m.server_id,m.payload_key,"
		" m.replaces_stanza_id,m.replaces_server_id,m.encryption,m.sender_device,m.source,m.hidden,m.is_note,"
		" m.receipt_state,m.receipt_time,m.displayed_state,m.displayed_time,m.server_stanza_id,m.added"
		" FROM message_fts f JOIN message m ON m.id=f.rowid"
		" WHERE message_fts MATCH :fts AND m.account=:account AND m.contact=:contact AND m.hidden=0 AND m.is_note=0");
	if (AFrom.isValid())
		sql.append(" AND m.server_time>=:from");
	if (ATo.isValid())
		sql.append(" AND m.server_time<=:to");
	// The page direction must follow the request order like the LIKE fallback
	// does: a capped descending request wants the newest maxItems matches, not
	// the oldest ones. The outer pass below restores the canonical ascending.
	sql.append(AOrder==Qt::AscendingOrder ? " ORDER BY m.server_time ASC, m.id ASC" : " ORDER BY m.server_time DESC, m.id DESC");
	if (AMaxItems > 0)
		sql.append(QString(" LIMIT %1").arg(AMaxItems));
	sql.append(") ORDER BY server_time ASC, id ASC");

	QSqlQuery query(database());
	query.prepare(sql);
	query.bindValue(":fts",ftsQuery(AText));
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AContactJid.bare());
	if (AFrom.isValid())
		query.bindValue(":from",AFrom.toSecsSinceEpoch());
	if (ATo.isValid())
		query.bindValue(":to",ATo.toSecsSinceEpoch());
	if (!query.exec())
	{
		LOG_WARNING(QString("FTS search failed, falling back to LIKE: %1").arg(query.lastError().text()));
		return searchByLike(AStreamJid,AContactJid,AFrom,ATo,AOrder,AMaxItems,AText);
	}
	while (query.next())
		records.append(recordFromQuery(query));
	return records;
}

// Builds a quoted, prefix FTS5 expression from free text: every word becomes
// an AND-ed "word*" term, so a partial query still matches and punctuation in
// the user input cannot turn into FTS operators.
QString StoreDatabase::ftsQuery(const QString &AText)
{
	QStringList words;
	QString word;
	const QChar *chars = AText.constData();
	for (int i=0; i<AText.size(); i++)
	{
		const QChar c = chars[i];
		if (c.isLetterOrNumber())
			word += c;
		else if (!word.isEmpty())
		{
			words.append(word);
			word.clear();
		}
	}
	if (!word.isEmpty())
		words.append(word);
	QStringList terms;
	foreach (const QString &w, words)
	{
		QString quoted = w;
		quoted.replace('"',"\"\"");
		terms.append("\""+quoted+"\"*");
	}
	return terms.join(" AND ");
}

QList<IMessageStoreRecord> StoreDatabase::searchByLike(const Jid &AStreamJid, const Jid &AContactJid,
	const QDateTime &AFrom, const QDateTime &ATo, Qt::SortOrder AOrder, int AMaxItems, const QString &AText)
{
	QList<IMessageStoreRecord> records;
	QString inner = "SELECT * FROM message WHERE account=:account AND contact=:contact AND hidden=0";
	if (AFrom.isValid())
		inner.append(" AND server_time>=:from");
	if (ATo.isValid())
		inner.append(" AND server_time<=:to");
	if (!AText.isEmpty())
	{
		// A text search is about messages, not status lines; the FTS branch
		// already filters them, so keep both search paths identical. Plain
		// history reads (empty text) still include notes for loadHeaders().
		inner.append(" AND is_note=0");
		inner.append(" AND body LIKE :text ESCAPE '\\'");
	}
	inner.append(AOrder==Qt::AscendingOrder ? " ORDER BY server_time ASC, id ASC" : " ORDER BY server_time DESC, id DESC");
	if (AMaxItems > 0)
		inner.append(QString(" LIMIT %1").arg(AMaxItems));

	QSqlQuery query(database());
	query.prepare(QString("SELECT * FROM (%1) ORDER BY server_time ASC, id ASC").arg(inner));
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AContactJid.bare());
	if (AFrom.isValid())
		query.bindValue(":from",AFrom.toSecsSinceEpoch());
	if (ATo.isValid())
		query.bindValue(":to",ATo.toSecsSinceEpoch());
	if (!AText.isEmpty())
	{
		QString escaped = AText;
		escaped.replace("\\","\\\\").replace("%","\\%").replace("_","\\_");
		query.bindValue(":text","%"+escaped+"%");
	}
	if (!query.exec())
	{
		LOG_ERROR(QString("Failed to load stored message range: %1").arg(query.lastError().text()));
		return records;
	}
	while (query.next())
		records.append(recordFromQuery(query));
	return records;
}

bool StoreDatabase::removeMessagesRange(const Jid &AStreamJid, const Jid &AContactJid,
	const QDateTime &AFrom, const QDateTime &ATo, const QString &AThreadId)
{
	if (!FReady || !AStreamJid.isValid() || !AContactJid.isValid())
		return false;

	QString sql = "DELETE FROM message WHERE account=:account AND contact=:contact";
	if (AFrom.isValid())
		sql.append(" AND server_time>=:from");
	if (ATo.isValid())
		sql.append(" AND server_time<=:to");
	if (!AThreadId.isEmpty())
		sql.append(" AND thread_id=:thread");

	QSqlQuery remove(database());
	remove.prepare(sql);
	remove.bindValue(":account",AStreamJid.bare());
	remove.bindValue(":contact",AContactJid.bare());
	if (AFrom.isValid())
		remove.bindValue(":from",AFrom.toSecsSinceEpoch());
	if (ATo.isValid())
		remove.bindValue(":to",ATo.toSecsSinceEpoch());
	if (!AThreadId.isEmpty())
		remove.bindValue(":thread",AThreadId);
	if (!remove.exec())
	{
		LOG_ERROR(QString("Failed to remove stored messages: %1").arg(remove.lastError().text()));
		return false;
	}
	const int removed = remove.numRowsAffected();

	// The coverage of the deleted window is gone with its rows: drop the
	// conversation ranges so the next synchronization may fetch what the user
	// just deleted instead of trusting the stale coverage.
	QSqlQuery ranges(database());
	ranges.prepare("DELETE FROM mam_range WHERE account=:account AND with_jid=:contact");
	ranges.bindValue(":account",AStreamJid.bare());
	ranges.bindValue(":contact",AContactJid.bare());
	ranges.exec();

	LOG_INFO(QString("Removed %1 stored messages, account=%2, with=%3")
		.arg(removed).arg(AStreamJid.bare()).arg(AContactJid.bare()));
	return true;
}

IMessageStoreRecord StoreDatabase::recordFromQuery(const QSqlQuery &AQuery)
{
	IMessageStoreRecord record;
	record.rowId = AQuery.value("id").toLongLong();
	record.streamJid = Jid(rowText(AQuery,"account"));
	record.contactJid = Jid(rowText(AQuery,"contact"));
	record.resource = rowText(AQuery,"resource");
	record.directionIn = AQuery.value("direction").toInt()==1;
	record.type = AQuery.value("msg_type").toInt();
	record.serverTime = QDateTime::fromSecsSinceEpoch(AQuery.value("server_time").toLongLong());
	record.localTime = QDateTime::fromSecsSinceEpoch(AQuery.value("local_time").toLongLong());
	record.subject = rowText(AQuery,"subject");
	record.body = rowText(AQuery,"body");
	record.threadId = rowText(AQuery,"thread_id");
	record.stanzaId = rowText(AQuery,"stanza_id");
	record.serverId = rowText(AQuery,"server_id");
	record.payloadKey = rowText(AQuery,"payload_key");
	record.replacesStanzaId = rowText(AQuery,"replaces_stanza_id");
	record.replacesServerId = rowText(AQuery,"replaces_server_id");
	record.encryption = AQuery.value("encryption").toInt();
	record.senderDevice = AQuery.value("sender_device").toLongLong();
	record.source = AQuery.value("source").toInt();
	record.isNote = AQuery.value("is_note").toInt()==1;
	record.receiptState = AQuery.value("receipt_state").toInt();
	record.receiptTime = AQuery.value("receipt_time").toLongLong();
	record.displayedState = AQuery.value("displayed_state").toInt();
	record.displayedTime = AQuery.value("displayed_time").toLongLong();
	record.serverStanzaId = rowText(AQuery,"server_stanza_id");
	return record;
}

IMessageStoreRecord StoreDatabase::findMessage(const Jid &AStreamJid, const QString &AId)
{
	return findMessage(AStreamJid,Jid::null,AId);
}

IMessageStoreRecord StoreDatabase::findMessage(const Jid &AStreamJid, const Jid &AContactJid, const QString &AId)
{
	if (!FReady || !AStreamJid.isValid() || AId.isEmpty())
		return IMessageStoreRecord();

	// Every identity of the message matches: the origin id, the archive id and
	// the OMEMO payload hash; each has its own (account,*) index. The newest
	// match wins. A contact scope is mandatory for bare ids: stanza_id is only
	// unique per (account, contact), so without it an OMEMO recovery could read
	// the plaintext of a different conversation.
	QString sql = "SELECT * FROM message WHERE account=:account AND is_note=0";
	if (AContactJid.isValid())
		sql.append(" AND contact=:contact");
	sql.append(" AND (stanza_id=:id OR server_id=:id OR payload_key=:id)"
		" ORDER BY id DESC LIMIT 1");
	QSqlQuery query(database());
	query.prepare(sql);
	query.bindValue(":account",AStreamJid.bare());
	if (AContactJid.isValid())
		query.bindValue(":contact",AContactJid.bare());
	query.bindValue(":id",AId);
	if (!query.exec() || !query.next())
		return IMessageStoreRecord();
	return recordFromQuery(query);
}

static qint64 findMarkRow(QSqlDatabase ADatabase, const QString &AAccount,
	const QString &AContact, const QString &AId, qint64 *ATime = NULL)
{
	QSqlQuery query(ADatabase);
	query.prepare("SELECT id,server_time FROM message WHERE account=:account AND contact=:contact"
		" AND is_note=0 AND (stanza_id=:id OR server_id=:id) ORDER BY id DESC LIMIT 1");
	query.bindValue(":account",AAccount);
	query.bindValue(":contact",AContact);
	query.bindValue(":id",AId);
	if (!query.exec() || !query.next())
		return -1;
	if (ATime != NULL)
		*ATime = query.value(1).toLongLong();
	return query.value(0).toLongLong();
}

bool StoreDatabase::setMessageReceipt(const Jid &AStreamJid, const Jid &AContactJid,
	const QString &AStanzaId, int AState, qint64 ATime)
{
	if (!FReady || !AStreamJid.isValid() || !AContactJid.isValid() || AStanzaId.isEmpty() || AState <= 0)
		return false;
	const qint64 rowId = findMarkRow(database(),AStreamJid.bare(),AContactJid.bare(),AStanzaId);
	if (rowId < 0)
		return false;
	QSqlQuery update(database());
	update.prepare("UPDATE message SET receipt_state=:state, receipt_time=:time"
		" WHERE id=:id AND receipt_state<:state");
	update.bindValue(":state",AState);
	update.bindValue(":time",ATime);
	update.bindValue(":id",rowId);
	return update.exec() && update.numRowsAffected() > 0;
}

bool StoreDatabase::setMessageDisplayed(const Jid &AStreamJid, const Jid &AContactJid,
	const QString &AStanzaId, int AState, qint64 ATime)
{
	if (!FReady || !AStreamJid.isValid() || !AContactJid.isValid() || AStanzaId.isEmpty() || AState <= 0)
		return false;
	qint64 targetTime = 0;
	const qint64 rowId = findMarkRow(database(),AStreamJid.bare(),AContactJid.bare(),AStanzaId,&targetTime);
	if (rowId < 0)
		return false;

	QString sql = "UPDATE message SET displayed_state=:state, displayed_time=:time WHERE id=:id AND displayed_state<:state";
	if (AState >= IMessageStore::Displayed)
	{
		// XEP-0333 markers are cumulative: everything up to the referenced
		// message is displayed. Use the store's own arrival order (rowId) for
		// messages sharing a second, not the wall-clock records of the old
		// per-plugin JSON files.
		sql = "UPDATE message SET displayed_state=:state, displayed_time=:time"
			" WHERE account=:account AND contact=:contact AND is_note=0 AND displayed_state<:state"
			" AND (server_time<:target_time OR (server_time=:target_time AND id<=:target_id))";
	}
	QSqlQuery update(database());
	update.prepare(sql);
	update.bindValue(":account",AStreamJid.bare());
	update.bindValue(":contact",AContactJid.bare());
	update.bindValue(":state",AState);
	update.bindValue(":time",ATime);
	update.bindValue(":id",rowId);
	update.bindValue(":target_time",targetTime);
	update.bindValue(":target_id",rowId);
	return update.exec() && update.numRowsAffected() > 0;
}

QString StoreDatabase::pendingMarkerId(const Jid &AStreamJid, const Jid &AWith)
{
	if (!FReady || !AStreamJid.isValid() || !AWith.isValid())
		return QString();
	QSqlQuery query(database());
	query.prepare("SELECT stanza_id FROM message WHERE account=:account AND contact=:contact"
		" AND is_note=0 AND hidden=0 AND direction=1 AND displayed_state=:state AND stanza_id<>''"
		" ORDER BY server_time DESC, id DESC LIMIT 1");
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AWith.bare());
	query.bindValue(":state",IMessageStore::DisplayMarkable);
	return query.exec() && query.next() ? query.value(0).toString() : QString();
}

QString StoreDatabase::lastDisplayedStanzaId(const Jid &AStreamJid, const Jid &AWith)
{
	if (!FReady || !AStreamJid.isValid() || !AWith.isValid())
		return QString();
	QSqlQuery query(database());
	query.prepare("SELECT server_stanza_id FROM message WHERE account=:account AND contact=:contact"
		" AND is_note=0 AND hidden=0 AND direction=1 AND displayed_state=:state"
		" AND server_stanza_id<>'' ORDER BY server_time DESC, id DESC LIMIT 1");
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AWith.bare());
	query.bindValue(":state",IMessageStore::Displayed);
	return query.exec() && query.next() ? query.value(0).toString() : QString();
}

IMessageStoreRecord StoreDatabase::findMessageByTime(const Jid &AStreamJid, const Jid &AContactJid, qint64 AServerSeconds)
{
	if (!FReady || !AStreamJid.isValid() || !AContactJid.isValid() || AServerSeconds <= 0)
		return IMessageStoreRecord();

	// The +-3 s window of the OMEMO archive bridge (client/server clock skew
	// between the live stamp and the stored <delay>): nearest stamp first.
	// Notes never take part: their bodies are status lines, not message text.
	QSqlQuery query(database());
	query.prepare("SELECT * FROM message WHERE account=:account AND contact=:contact AND is_note=0"
		" AND server_time BETWEEN :lo AND :hi ORDER BY ABS(server_time-:at) ASC, id DESC LIMIT 1");
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AContactJid.bare());
	query.bindValue(":lo",AServerSeconds-3);
	query.bindValue(":hi",AServerSeconds+3);
	query.bindValue(":at",AServerSeconds);
	if (!query.exec() || !query.next())
		return IMessageStoreRecord();
	return recordFromQuery(query);
}

QList<IMessageStoreRange> StoreDatabase::loadRanges(const Jid &AStreamJid, const Jid &AWith)
{
	QList<IMessageStoreRange> ranges;
	if (!FReady || !AStreamJid.isValid())
		return ranges;

	QSqlQuery query(database());
	query.prepare("SELECT * FROM mam_range WHERE account=:account AND with_jid=:with ORDER BY from_time ASC");
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":with",AWith.bare());
	if (!query.exec())
	{
		LOG_ERROR(QString("Failed to load archive ranges: %1").arg(query.lastError().text()));
		return ranges;
	}
	while (query.next())
	{
		IMessageStoreRange range;
		range.rowId = query.value("id").toLongLong();
		range.streamJid = Jid(rowText(query,"account"));
		range.archiveJid = Jid(rowText(query,"archive_jid"));
		range.withJid = Jid(rowText(query,"with_jid"));
		range.fromId = rowText(query,"from_id");
		range.fromTime = query.value("from_time").toLongLong();
		range.toId = rowText(query,"to_id");
		range.toTime = query.value("to_time").toLongLong();
		range.fromEnd = query.value("from_end").toBool();
		ranges.append(range);
	}
	return ranges;
}

QDateTime StoreDatabase::oldestMessageTime(const Jid &AStreamJid, const Jid &AWith)
{
	QDateTime oldest;
	if (!FReady || !AStreamJid.isValid() || !AWith.isValid())
		return oldest;

	QSqlQuery query(database());
	query.prepare("SELECT MIN(server_time) FROM message WHERE account=:account AND contact=:contact"
		" AND hidden=0 AND is_note=0");
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":contact",AWith.bare());
	if (!query.exec() || !query.next())
	{
		LOG_ERROR(QString("Failed to read the oldest stored message: %1").arg(query.lastError().text()));
		return oldest;
	}
	if (!query.value(0).isNull() && query.value(0).isValid())
		oldest = QDateTime::fromSecsSinceEpoch(query.value(0).toLongLong());
	return oldest;
}

int StoreDatabase::applyRetention(int ADays, bool ACompact)
{
	if (!FReady || ADays<=0)
		return 0;

	const qint64 cutoff = QDateTime::currentDateTime().addDays(-ADays).toSecsSinceEpoch();
	QSqlQuery query(database());
	if (!query.exec(QStringLiteral("DELETE FROM message WHERE server_time<%1").arg(cutoff)))
	{
		LOG_ERROR(QString("Failed to apply message store retention: %1").arg(query.lastError().text()));
		return 0;
	}
	const int removed = query.numRowsAffected();
	if (!query.exec(QStringLiteral("DELETE FROM mam_range WHERE to_time<%1").arg(cutoff)))
		LOG_ERROR(QString("Failed to drop old archive coverage: %1").arg(query.lastError().text()));

	// VACUUM rewrites the database and needs an exclusive lock. Startup calls
	// with ACompact=true (the writer is not open yet); a runtime option change
	// passes false because the writer holds a second connection and may be
	// inside a batch transaction - a VACUUM there only logs SQLITE_BUSY.
	if (ACompact)
	{
		if (!query.exec(QStringLiteral("VACUUM")))
			LOG_WARNING(QString("Failed to compact the message store: %1").arg(query.lastError().text()));
		else
			LOG_INFO(QString("Message store retention removed %1 rows and compacted the database").arg(removed));
	}
	else if (removed > 0)
		LOG_INFO(QString("Message store retention removed %1 rows (compaction deferred)").arg(removed));
	return removed;
}

bool StoreDatabase::isCovered(const Jid &AStreamJid, const Jid &AWith,
	const QDateTime &AFrom, const QDateTime &ATo) const
{
	if (!FReady || !AStreamJid.isValid() || !AWith.isValid())
		return false;
	const qint64 to = ATo.isValid() ? ATo.toSecsSinceEpoch() : QDateTime::currentDateTime().toSecsSinceEpoch();
	const qint64 from = AFrom.isValid() ? AFrom.toSecsSinceEpoch() : 1;
	if (from > to)
		return false;

	QSqlQuery query(database());
	query.prepare("SELECT from_time,to_time,from_end FROM mam_range WHERE account=:account AND with_jid=:with"
		" ORDER BY from_time ASC");
	query.bindValue(":account",AStreamJid.bare());
	query.bindValue(":with",AWith.bare());
	if (!query.exec())
	{
		LOG_ERROR(QString("Failed to read archive coverage: %1").arg(query.lastError().text()));
		return false;
	}

	// saveRange keeps the rows disjoint and ordered, so a single pass over them
	// is enough: every next range must start before the covered cursor advances.
	qint64 covered = from;
	bool first = true;
	while (query.next())
	{
		const qint64 rangeFrom = query.value(0).toLongLong();
		const qint64 rangeTo = query.value(1).toLongLong();
		const bool fromEnd = query.value(2).toBool();
		if (first && fromEnd)
			covered = from;          // the server has nothing before this range
		else if (rangeFrom > covered)
			return false;            // a hole between the ranges
		covered = qMax(covered,rangeTo+1);
		if (covered > to)
			return true;
		first = false;
	}
	return false;
}

void StoreDatabase::trackRange(const IMessageStoreRecord &ARecord)
{
	if (!ARecord.streamJid.isValid() || !ARecord.contactJid.isValid() || !ARecord.serverTime.isValid())
		return;

	const qint64 time = ARecord.serverTime.toSecsSinceEpoch();
	if (time <= 0)
		return;

	const QString key = ARecord.streamJid.bare()+"|"+ARecord.contactJid.bare();
	// A discontinuity means a separate fetch window: flush what was collected so
	// far instead of stretching one row over the hole.
	if (FPendingRanges.contains(key))
	{
		const IMessageStoreRange &pending = FPendingRanges.value(key);
		if (time < pending.fromTime - RANGES_GAP_SEC || time > pending.toTime + RANGES_GAP_SEC)
			flushRanges();
	}

	const QString id = !ARecord.serverId.isEmpty() ? ARecord.serverId : ARecord.stanzaId;
	IMessageStoreRange &range = FPendingRanges[key];
	if (range.fromTime <= 0)
	{
		range.streamJid = ARecord.streamJid;
		range.archiveJid = ARecord.streamJid; // the server owning the account archive
		range.withJid = ARecord.contactJid;
		range.fromTime = time;
		range.toTime = time;
		range.fromId = id;
		range.toId = id;
	}
	else
	{
		if (time < range.fromTime)
		{
			range.fromTime = time;
			range.fromId = id;
		}
		if (time > range.toTime)
		{
			range.toTime = time;
			range.toId = id;
		}
	}
	FRangesTimer->start(RANGES_FLUSH_MS);
}

void StoreDatabase::flushRanges()
{
	FRangesTimer->stop();
	if (FPendingRanges.isEmpty())
		return;

	const QHash<QString,IMessageStoreRange> ranges = FPendingRanges;
	FPendingRanges.clear();
	if (!FReady)
		return;

	beginBatch();
	for (QHash<QString,IMessageStoreRange>::const_iterator it = ranges.constBegin(); it != ranges.constEnd(); ++it)
		saveRange(it.value());
	endBatch();
}

void StoreDatabase::onRangesTimer()
{
	flushRanges();
}

bool StoreDatabase::saveRange(const IMessageStoreRange &ARange)
{
	if (!FReady || !ARange.streamJid.isValid() || !ARange.archiveJid.isValid() ||
		ARange.fromTime <= 0 || ARange.toTime < ARange.fromTime)
		return false;

	QSqlDatabase db = database();
	// Coverage ranges are kept disjoint: every row overlapping the new interval
	// is unioned into a single range, so the table stays minimal and the sync
	// driver can walk the gaps between the rows it reads back (dino model).
	QSqlQuery overlapping(db);
	overlapping.prepare("SELECT id,from_id,from_time,to_id,to_time,from_end FROM mam_range"
		" WHERE account=:account AND archive_jid=:archive AND with_jid=:with"
		"  AND from_time<=:to AND to_time>=:from ORDER BY from_time ASC");
	overlapping.bindValue(":account",ARange.streamJid.bare());
	overlapping.bindValue(":archive",ARange.archiveJid.bare());
	overlapping.bindValue(":with",ARange.withJid.bare());
	overlapping.bindValue(":to",ARange.toTime);
	overlapping.bindValue(":from",ARange.fromTime);
	if (!overlapping.exec())
	{
		LOG_ERROR(QString("Failed to read overlapping archive ranges: %1").arg(overlapping.lastError().text()));
		return false;
	}

	qint64 mergedFrom = ARange.fromTime, mergedTo = ARange.toTime, mergedId = -1;
	QString mergedFromId = ARange.fromId, mergedToId = ARange.toId;
	bool mergedFromEnd = ARange.fromEnd;
	QList<qint64> consumed;
	while (overlapping.next())
	{
		const qint64 id = overlapping.value("id").toLongLong();
		const qint64 rowFrom = overlapping.value("from_time").toLongLong();
		const qint64 rowTo = overlapping.value("to_time").toLongLong();
		if (rowFrom < mergedFrom)
		{
			mergedFrom = rowFrom;
			mergedFromId = overlapping.value("from_id").toString();
			mergedFromEnd = overlapping.value("from_end").toBool();
		}
		else if (rowFrom == mergedFrom && !mergedFromEnd)
		{
			// same left edge: an already-known server end wins over a guess
			mergedFromEnd = overlapping.value("from_end").toBool();
		}
		if (rowTo > mergedTo)
		{
			mergedTo = rowTo;
			mergedToId = overlapping.value("to_id").toString();
		}
		if (mergedId < 0)
			mergedId = id;
		else
			consumed.append(id);
	}

	if (mergedId < 0)
	{
		QSqlQuery insert(db);
		insert.prepare("INSERT INTO mam_range (account,archive_jid,with_jid,from_id,from_time,to_id,to_time,from_end)"
			" VALUES (:account,:archive,:with,:from_id,:from_time,:to_id,:to_time,:from_end)");
		insert.bindValue(":account",ARange.streamJid.bare());
		insert.bindValue(":archive",ARange.archiveJid.bare());
		insert.bindValue(":with",ARange.withJid.bare());
		insert.bindValue(":from_id",ARange.fromId);
		insert.bindValue(":from_time",ARange.fromTime);
		insert.bindValue(":to_id",ARange.toId);
		insert.bindValue(":to_time",ARange.toTime);
		insert.bindValue(":from_end",ARange.fromEnd);
		return insert.exec();
	}

	QSqlQuery update(db);
	update.prepare("UPDATE mam_range SET from_id=:from_id,from_time=:from_time,to_id=:to_id,to_time=:to_time,from_end=:from_end WHERE id=:id");
	update.bindValue(":from_id",mergedFromId);
	update.bindValue(":from_time",mergedFrom);
	update.bindValue(":to_id",mergedToId);
	update.bindValue(":to_time",mergedTo);
	update.bindValue(":from_end",mergedFromEnd);
	update.bindValue(":id",mergedId);
	if (!update.exec())
	{
		LOG_ERROR(QString("Failed to merge archive range: %1").arg(update.lastError().text()));
		return false;
	}
	if (!consumed.isEmpty())
	{
		QStringList ids;
		for (qint64 id : consumed)
			ids.append(QString::number(id));
		QSqlQuery remove(db);
		remove.prepare(QString("DELETE FROM mam_range WHERE id IN (%1)").arg(ids.join(',')));
		if (!remove.exec())
			LOG_ERROR(QString("Failed to drop merged archive ranges: %1").arg(remove.lastError().text()));
	}
	return true;
}

void StoreDatabase::beginBatch()
{
	if (FReady)
	{
		if (FBatchDepth == 0)
			database().transaction();
		FBatchDepth++;
	}
}

void StoreDatabase::endBatch()
{
	if (!FReady || FBatchDepth <= 0)
		return;
	if (--FBatchDepth == 0)
	{
		QSqlDatabase db = database();
		if (!db.commit())
		{
			LOG_ERROR(QString("Failed to commit the message store batch: %1").arg(db.lastError().text()));
			db.rollback();
		}
	}
}
