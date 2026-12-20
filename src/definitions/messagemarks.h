#ifndef MESSAGEMARKS_H
#define MESSAGEMARKS_H

#include <QChar>

// The transient bounds of the copyable message body. The style engine injects
// them around the body of a message, parses the whole content in a single
// insertion, and resolves the characters to a registered range of
// IMessageDocumentContextManager (registerMessageBody/messageBodyRanges)
// before removing them from the document. The copy paths and the vim plugin
// query the ranges, they never scan the text: invisible anchors kept in the
// text depend on the font coverage, and the old permanent bounds painted as
// glyph boxes on Windows (the system fonts miss the Specials block).
// Receipts, chat markers and the edited pencil no longer place invisible
// anchors in the text at all: they resolve their visible glyph once inside
// the message's marks region and keep a live QTextCursor from
// IMessageDocumentContextManager/2.1. The remaining legacy zero-width tokens
// (the OMEMO/reaction anchors and messagecorrect's live-patch pins) are
// tolerated because both platforms' fonts cover U+200B..U+200D/U+2060..U+206F.
#define SMS_MESSAGE_BODY_START             QChar(0xFFF9)
#define SMS_MESSAGE_BODY_END               QChar(0xFFFA)

// Reserved content slot filled with the message marks (delivery receipts,
// chat markers, the edited note and the OMEMO status).
#define MSM_CONTENT_SLOT_MARKS              "marks"

// CSS classes used to paint the message marks. A style variant defines their
// appearance in its Variants/*.css file, the plugins only emit the class names.
#define MSMC_MARK_PENDING                   "vacuum-marks-pending"
#define MSMC_MARK_DELIVERED                 "vacuum-marks-delivered"
#define MSMC_MARK_DISPLAYED                 "vacuum-marks-displayed"
#define MSMC_MARK_EDITED                    "vacuum-marks-edited"
#define MSMC_MARK_OMEMO                     "vacuum-marks-omemo"
#define MSMC_MARK_OMEMO_OPEN                "vacuum-marks-omemo-open"
#define MSMC_MARK_OMEMO_UNENCRYPTED         "vacuum-marks-omemo-unencrypted"
#define MSMC_MARK_OMEMO_FAILED              "vacuum-marks-omemo-failed"
#define MSMC_MARK_OMEMO_UNTRUSTED           "vacuum-marks-omemo-untrusted"
#define MSMC_MARK_OMEMO_BLOCKED             "vacuum-marks-omemo-blocked"

// The reactions line under the message body (XEP-0444). It is laid out as a
// table of one-cell chips: a table cell is the only element Qt draws a border
// and a background for, the style variant decides how the chips look.
#define MSMC_MARK_REACTIONS                 "vacuum-reactions"
#define MSMC_MARK_REACTION                  "vacuum-reaction"
#define MSMC_MARK_REACTION_OWN              "vacuum-reaction-own"
#define MSMC_MARK_REACTION_ADD              "vacuum-reaction-add"

#endif // MESSAGEMARKS_H
