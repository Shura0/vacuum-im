#ifndef MESSAGEMARKGATE_H
#define MESSAGEMARKGATE_H

#include <definitions/namespaces.h>
#include <utils/message.h>

// The common eligibility gate for the 1:1 mark protocols (XEP-0184 receipts
// and XEP-0333 chat markers). Both plugins used to spell it out separately,
// so a fix to one of the carbon/own-account cases silently missed the other.
// Protocol-specific element checks and disco stay in the plugins.
inline bool isOneToOneMarkEligible(const Jid &AStreamJid, const Message &AMessage, bool AIncoming)
{
	if (AMessage.type()!=Message::Chat || AMessage.body().isEmpty())
		return false;
	// Carbon copies are processed by the client that received the original.
	if (!AMessage.stanza().firstElement("sent",NS_MESSAGE_CARBONS).isNull()
		|| !AMessage.stanza().firstElement("received",NS_MESSAGE_CARBONS).isNull())
		return false;
	// Our own messages mirrored from another resource never mark anything.
	if (AStreamJid.isValid())
	{
		const Jid peer = AIncoming ? AMessage.fromJid() : AMessage.toJid();
		if (peer.pBare()==AStreamJid.pBare())
			return false;
	}
	return true;
}

#endif // MESSAGEMARKGATE_H
