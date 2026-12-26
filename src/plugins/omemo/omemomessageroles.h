#ifndef OMEMOMESSAGEROLES_H
#define OMEMOMESSAGEROLES_H

#include <QHash>
#include <QVariant>
#include <utils/message.h>
#include <definitions/messagedataroles.h>

// The archive replay carries the delivery source and the XEP-0313 result id in
// data roles, not in the stanza DOM. An OMEMO rebuild creates a new Message, so
// it has to carry these roles over explicitly: without them a MAM replay is
// stored as a live message, its coverage credit is lost and server-id dedup
// stops working. Keeping the list here lets the offscreen harness check it.
static inline QHash<int,QVariant> omemoPreservedRoles(const Message &AMessage)
{
	static const int roles[] = {
		MDR_MESSAGE_DIRECTION, MDR_MESSAGE_ID, MDR_MESSAGE_ARCHIVE_ID,
		MDR_MESSAGE_SOURCE, MDR_MESSAGE_EDITED, MDR_MESSAGE_STORE_ROW_ID,
		MDR_MESSAGE_RECEIPT_STATE, MDR_MESSAGE_DISPLAYED_STATE
	};
	QHash<int,QVariant> result;
	for (int role : roles)
	{
		const QVariant value = AMessage.data(role);
		if (!value.isNull())
			result.insert(role,value);
	}
	return result;
}

// A row served by the local store carries its OMEMO status in an <omemo>
// marker and its row id in MDR_MESSAGE_STORE_ROW_ID.  The row is the decrypted
// source of truth: the server keeps the wire envelope we sent from another
// device, and a MAM replay of it can fail to decrypt ("cannot parse signal
// message") after the ratchet moved on.  Such a replay must not overwrite the
// glyph of the message we already have in plaintext locally.
static inline bool omemoStoredStatusApplies(const Message &AMessage, bool AHasCachedStatus)
{
	return !AHasCachedStatus || AMessage.data(MDR_MESSAGE_STORE_ROW_ID).toLongLong() > 0;
}

#endif // OMEMOMESSAGEROLES_H
