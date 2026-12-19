#ifndef DEF_MESSAGESOURCES_H
#define DEF_MESSAGESOURCES_H

// How a message reached the local inbox. The values match IMessageStore::Source
// so a store row can keep the origin of the delivery without a second enum.
#define MESSAGE_SOURCE_LIVE       0   // a stanza received or sent by this client
#define MESSAGE_SOURCE_CARBON     1   // a XEP-0280 copy from another own device
#define MESSAGE_SOURCE_ARCHIVE    2   // a server archive replay or a history read
#define MESSAGE_SOURCE_IMPORT     3   // imported from an older local archive

#endif // DEF_MESSAGESOURCES_H
