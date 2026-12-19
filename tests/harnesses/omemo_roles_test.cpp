// Offscreen check that an OMEMO rebuild carries the pipeline data roles over:
// a MAM replay loses its source/archive id otherwise, so the store tags it as
// live and never credits the XEP-0313 coverage range.
#include <QCoreApplication>
#include <cstdio>
#include <definitions/messagesources.h>
#include <interfaces/imessageprocessor.h>
#include "omemomessageroles.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);

	Message m;
	m.setData(MDR_MESSAGE_DIRECTION,IMessageProcessor::DirectionIn);
	m.setData(MDR_MESSAGE_ID,"msg-1");
	m.setData(MDR_MESSAGE_SOURCE,MESSAGE_SOURCE_ARCHIVE);
	m.setData(MDR_MESSAGE_ARCHIVE_ID," mam-result-7 ");

	const QHash<int,QVariant> roles = omemoPreservedRoles(m);
	CHECK(roles.contains(MDR_MESSAGE_DIRECTION),"direction role preserved");
	CHECK(roles.contains(MDR_MESSAGE_ID),"message id role preserved");
	CHECK(roles.value(MDR_MESSAGE_SOURCE).toInt()==MESSAGE_SOURCE_ARCHIVE,"archive source survives the rebuild");
	CHECK(roles.value(MDR_MESSAGE_ARCHIVE_ID).toString()==" mam-result-7 ","archive id survives the rebuild");

	// A fresh Message rebuilt with setData(roles) keeps the same identities, so
	// dedup and ordering still agree after decryption.
	Message rebuilt;
	rebuilt.setData(roles);
	CHECK(rebuilt.data(MDR_MESSAGE_SOURCE).toInt()==MESSAGE_SOURCE_ARCHIVE,
		"rebuilt message keeps the archive source");
	CHECK(rebuilt.data(MDR_MESSAGE_ARCHIVE_ID)==m.data(MDR_MESSAGE_ARCHIVE_ID),
		"rebuilt message keeps the archive id");

	Message plain;
	plain.setData(MDR_MESSAGE_SOURCE,MESSAGE_SOURCE_LIVE);
	const QHash<int,QVariant> plainRoles = omemoPreservedRoles(plain);
	CHECK(!plainRoles.contains(MDR_MESSAGE_ARCHIVE_ID),"unset roles are not invented");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
