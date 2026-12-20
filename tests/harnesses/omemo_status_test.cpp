// Offscreen check of the OMEMO mark status of a store-served row. The server
// archives the wire envelope of a message sent from another of our devices;
// replaying it after the ratchet advanced fails to decrypt and stamps the
// message id as failed. The local store row already carries the decrypted
// plaintext and its own <omemo status> marker, so it must win over that
// failure - otherwise a delivered outgoing message shows a red warning sign.
#include <QCoreApplication>
#include <cstdio>
#include <definitions/messagedataroles.h>
#include "omemomessageroles.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);

	Message stored;
	stored.setData(MDR_MESSAGE_STORE_ROW_ID,6667);

	Message live;

	CHECK(omemoStoredStatusApplies(stored,true),
		"a store row restores its persisted status over a failed replay");
	CHECK(!omemoStoredStatusApplies(live,true),
		"a live message keeps its real decryption failure status");
	CHECK(omemoStoredStatusApplies(stored,false),
		"a store row still applies its status with an empty status map");
	CHECK(omemoStoredStatusApplies(live,false),
		"a live message still applies its status with an empty status map");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
