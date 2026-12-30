#ifndef DEF_MESSAGEDATAROLERS_H
#define DEF_MESSAGEDATAROLERS_H

enum MessageDataRoles {
	MDR_MESSAGE_ID,
	MDR_MESSAGE_DIRECTION,
	MDR_MESSAGE_ARCHIVE_ID,       // the XEP-0313 <result id=...> of an archived copy
	MDR_MESSAGE_SOURCE,           // MESSAGE_SOURCE_* of the delivery being saved
	MDR_MESSAGE_EDITED,           // a store row resolved from a XEP-0308 correction
	MDR_MESSAGE_STORE_ROW_ID,     // the store row id: arrival order for equal timestamps
	MDR_MESSAGE_RECEIPT_STATE,    // IMessageStore::ReceiptState of the stored row
	MDR_MESSAGE_DISPLAYED_STATE,  // IMessageStore::DisplayedState of the stored row
	MDR_MESSAGE_REPLACES_ID       // original id of the resolved correction chain, without <replace>
};

#endif
