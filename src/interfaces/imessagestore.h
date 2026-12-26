#ifndef IMESSAGESTORE_H
#define IMESSAGESTORE_H

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

#include <utils/jid.h>
#include <utils/message.h>

#define IMESSAGESTORE_UUID                      "{E4BB2034-8AC4-4DD8-A74C-7651410EBE74}"

// The local Dino-style message store: one SQLite database in the profile root
// (messages.db), one row per message, the body is kept as decrypted plaintext.
// There is deliberately no message cache and no ciphertext storage: a message
// is stored once when it is first known in the clear, the repeated deliveries
// of the same stanza (live copy, carbon copy, MAM replay) collapse into the
// existing row through the unique dedup indexes, and XEP-0308 corrections are
// resolved at the row level (the replaced versions are hidden, not deleted).
//
// The rows are the local history of a chat window when the store is the
// active local backend (the default): the store then claims the direct
// archiving and the file archive stays dormant until the store is switched
// off on the History options page.
struct IMessageStoreRecord
{
    Jid         streamJid;                // the account owning the conversation
    Jid         contactJid;               // the bare counterpart jid
    QString     resource;                 // the counterpart resource when known
    bool        directionIn;
    int         type;                     // MessageType value
    QDateTime   serverTime;               // the peer stamp (XEP-0203/XEP-0359 based)
    QDateTime   localTime;                // the local receive/send stamp
    QString     body;                     // the decrypted plaintext
    QString     subject;
    QString     threadId;
    QString     stanzaId;                 // the origin stanza id (XEP-0359 stanza-id)
    QString     serverId;                 // the archive id (XEP-0313 result-id)
    QString     payloadKey;               // sha256 of the OMEMO payload, when known
    QString     replacesStanzaId;         // XEP-0308 <replace/> target
    QString     replacesServerId;
    int         encryption;               // IMessageStore::Encryption value
    qint64      senderDevice;             // the OMEMO sender device when known
    int         source;                   // IMessageStore::Source value
    qint64      rowId;                    // assigned by the store, 0 when not stored
    bool        isNote;                   // a status line or a call note, not a message
    int         receiptState;             // IMessageStore::ReceiptState value
    qint64      receiptTime;              // unix seconds of the confirmation, 0 when none
    int         displayedState;           // IMessageStore::DisplayedState value
    qint64      displayedTime;
    QString     serverStanzaId;           // XEP-0359 <stanza-id by='our bare jid'/>

    IMessageStoreRecord() :
        directionIn(true), type(0), encryption(0), senderDevice(0), source(0), rowId(0), isNote(false),
        receiptState(0), receiptTime(0), displayedState(0), displayedTime(0) {}
};

// The coverage interval of the server archive of one conversation, as stored
// in the mam_range table. The ranges let the sync fetch only what is actually
// missing instead of re-requesting the same windows.
struct IMessageStoreRange
{
    Jid         streamJid;                // the account
    Jid         archiveJid;               // the archive owner queried (own bare jid or the room)
    Jid         withJid;                  // the conversation the range belongs to
    QString     fromId;                   // the server id of the earliest message of the range
    qint64      fromTime;                 // unix seconds of the earliest message
    QString     toId;                     // the server id of the latest message of the range
    qint64      toTime;
    bool        fromEnd;                  // the server has nothing before fromTime
    qint64      rowId;

    IMessageStoreRange() : fromTime(0), toTime(0), fromEnd(false), rowId(0) {}
};

class IMessageStore
{
public:
    enum Source {
        SourceLive = 0,                   // the message arrived or was sent live
        SourceCarbon,                     // the XEP-0280 carbon copy
        SourceArchive,                    // a MAM/XEP-0136 replay result
        SourceImport                      // imported from the local file archive
    };
    enum Encryption {
        EncPlain = 0,
        EncOmemo,
        EncPgp,
        EncOmemoBlocked                     // decrypted from an explicitly blocked device
    };
    // The delivery/display marks used to live in per-plugin JSON files; the
    // columns on the message row are now authoritative. A state only ever
    // moves forward: a late replay cannot turn a delivered message pending.
    enum ReceiptState {
        ReceiptNone = 0,                    // no receipt was requested
        ReceiptRequested,                   // <request/> was sent, no confirmation yet
        ReceiptDelivered                    // <received/> arrived
    };
    enum DisplayedState {
        DisplayNone = 0,                    // no chat marker involved
        DisplayMarkable,                    // <markable/> was seen, not displayed yet
        Displayed                           // a <displayed/> marker covered this row
    };

public:
    virtual QObject *instance() =0;
    virtual bool isReady() const =0;

    // The write side: returns the row id, or -1 when the record was dropped as
    // a duplicate or an invalid input. A correction supersedes the visible row
    // of the replaced message; a copy of an already superseded message is
    // stored hidden.
    virtual qint64 storeMessage(const IMessageStoreRecord &ARecord, int ASource) =0;

    // The read side: the ACount visible messages of the conversation before
    // ABefore (all when invalid), the newest first.
    virtual QList<IMessageStoreRecord> loadMessages(const Jid &AStreamJid, const Jid &AContactJid,
        const QDateTime &ABefore = QDateTime(), int ACount = 100) =0;

    // Looks a message up by any of its identities within the account, across
    // all contacts: the origin stanza id, the archive id or the OMEMO payload
    // hash (all stored as plain hex/base64 values, without a scheme prefix).
    // Hidden superseded rows are findable too: they carry the text of the
    // archive copies that reference them. The newest match wins.
    // Returns false when the account or the id is unknown.
    virtual bool findMessage(const Jid &AStreamJid, const QString &AId, IMessageStoreRecord &ARecord) =0;
    // The same lookup restricted to one conversation. Stanza ids are unique
    // only per (account, contact), so an account-wide lookup can return the
    // plaintext of a different contact - OMEMO recovery must use this overload
    // whenever it knows the peer. AContactJid of null keeps the wide lookup.
    virtual bool findMessage(const Jid &AStreamJid, const Jid &AContactJid,
        const QString &AId, IMessageStoreRecord &ARecord) =0;
    // Updates the mark state of the row identified by its stanza id in this
    // conversation. Displayed is cumulative: all rows up to the referenced one
    // (by the same dateTime-then-rowId order the chat uses) become displayed.
    // Returns false when no such row exists; states never downgrade.
    virtual bool setMessageReceipt(const Jid &AStreamJid, const Jid &AContactJid,
        const QString &AStanzaId, int AState, const QDateTime &ATime) =0;
    virtual bool setMessageDisplayed(const Jid &AStreamJid, const Jid &AContactJid,
        const QString &AStanzaId, int AState, const QDateTime &ATime) =0;
    // The single read watermark of a conversation. pendingMarkerId is the
    // newest incoming markable message we have not acknowledged yet (XEP-0333
    // sends one cumulative <displayed/> for it); lastDisplayedStanzaId is the
    // XEP-0359 id of the newest message we have read (XEP-0490 publishes it).
    virtual QString pendingMarkerId(const Jid &AStreamJid, const Jid &AWith) =0;
    virtual QString lastDisplayedStanzaId(const Jid &AStreamJid, const Jid &AWith) =0;
    // Finds the message of the contact whose server stamp is closest to
    // AServerSeconds within +-3 s (the clock-skew window of the OMEMO archive
    // bridges): the recovery of a copy whose ids were re-assigned by the server.
    virtual bool findMessageByTime(const Jid &AStreamJid, const Jid &AContactJid,
        qint64 AServerSeconds, IMessageStoreRecord &ARecord) =0;

    // True when the server archive windows of this conversation fully cover
    // [AFrom, ATo]. AFrom/ATo invalid mean -infinity / now. Used to decide
    // whether a chat history read can be pinned to the store alone: "has at
    // least one row" is not enough, the requested window must be covered.
    virtual bool isCovered(const Jid &AStreamJid, const Jid &AWith,
        const QDateTime &AFrom, const QDateTime &ATo) =0;
    // Timestamp of the oldest visible row of a conversation, invalid when the
    // store has no rows. A fresh chat window has no lower bound in its request,
    // so this is the effective start of what the store already holds: if the
    // coverage ranges reach from here to now, there is nothing to re-fetch
    // from the server archive on every reopen.
    virtual QDateTime oldestMessageTime(const Jid &AStreamJid, const Jid &AWith) =0;
    // The MAM coverage ranges of a conversation, the earliest range first.
    virtual QList<IMessageStoreRange> loadRanges(const Jid &AStreamJid, const Jid &AWith) =0;
    // True when the store already has rows for this conversation: chat history
    // reads are then pinned to the store instead of merging file/MAM copies.
    virtual bool hasMessages(const Jid &AStreamJid, const Jid &AContactJid) =0;
    // Inserts the range or extends the ranges it overlaps; the covered area of
    // the conversation never shrinks.
    virtual bool saveRange(const IMessageStoreRange &ARange) =0;

    // The batch scope for the bulk writes (an archive page, an import run).
    virtual void beginBatch() =0;
    virtual void endBatch() =0;

protected:
    virtual void readyChanged(bool AReady) =0;
};

Q_DECLARE_INTERFACE(IMessageStore, "Vacuum.Plugin.IMessageStore/1.9")

Q_DECLARE_METATYPE(IMessageStoreRecord)

#endif // IMESSAGESTORE_H
