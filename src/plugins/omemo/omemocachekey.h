#ifndef OEMOCACHEKEY_H
#define OEMOCACHEKEY_H

#include <QString>
#include <utils/jid.h>

// Key derivation of the OMEMO in-memory plaintext cache, shared by the write
// and the read path (OmemoAccount::cacheMessage/cachedMessage) so the two can
// never disagree. The key schemes:
//   "time:peer#secs" - carries its own peer, passes through unchanged
//   "payload:<hash>" - content-addressed (the same ciphertext is the same
//                      plaintext), passes through unchanged
//   bare stanza id   - only unique per (account, contact), so it is stored and
//                      looked up under a contact-scoped "cid:peer#id" key: an
//                      unscoped hit could hand one conversation another
//                      contact's decrypted body.
// A "time:" key whose embedded peer is not the requested contact is not a
// time key - it is a stanza id crafted to look like one - and is scoped like
// any bare id. A bare id without a peer has no key at all: it must not be
// cached (nobody could read it back scoped) and must not be read from the
// in-memory tier (the persistent store keeps the account-wide fallback).
static inline QString omemoCacheKey(const QString &AMessageId, const Jid &AContactJid)
{
	if (AMessageId.startsWith(QLatin1String("payload:")))
		return AMessageId;
	if (AMessageId.startsWith(QLatin1String("time:")))
	{
		const int sep = AMessageId.indexOf(QLatin1Char('#'));
		const QString peer = sep>5 ? AMessageId.mid(5,sep-5) : QString();
		if (!AContactJid.isValid() || peer==AContactJid.bare())
			return AMessageId;
	}
	if (AContactJid.isValid())
		return QStringLiteral("cid:%1#%2").arg(AContactJid.bare(),AMessageId);
	return QString();
}

#endif // OEMOCACHEKEY_H
