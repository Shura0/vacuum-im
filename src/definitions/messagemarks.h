#ifndef MESSAGEMARKS_H
#define MESSAGEMARKS_H

#include <QChar>

// Invisible bounds of the copyable message body. The style engine places
// them around the body only, so the sender, the time and the marks stay
// outside and are dropped when the selection is copied as plain text.
// The mark plugins use U+200B..U+200D and U+2060..U+206F as their invisible
// anchors, so the bounds must be different characters. Fonts may not carry
// zero-width glyphs for them (Windows fonts miss the Specials block), so
// the style engine must paint the bounds hidden, not just emit them.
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
