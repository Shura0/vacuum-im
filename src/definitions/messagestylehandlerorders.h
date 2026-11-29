#ifndef MESSAGESTYLEHANDLERORDERS_H
#define MESSAGESTYLEHANDLERORDERS_H

// For message styles processing content via IMessageStyleHandler
// (see src/interfaces/imessagestylemanager.h).

#define MSHO_IMAGEVIEWER                       200
#define MSHO_OMEMO                             280
#define MSHO_MESSAGERECEIPTS                   250
#define MSHO_MESSAGECHATMARKERS                260
#define MSHO_MESSAGEDISPLAYEDSYNC              265
#define MSHO_MESSAGECORRECT                    270
// The reactions line is placed after every other mark: the fragment starts a
// new line inside the message cell, so the marks contributed by the handlers
// with a lower order (and only those) stay on the body line.
#define MSHO_MESSAGEREACTIONS                  290

#endif // MESSAGESTYLEHANDLERORDERS_H
