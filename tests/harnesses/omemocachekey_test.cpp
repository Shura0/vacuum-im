// Offscreen check of the OMEMO in-memory cache key derivation: a bare stanza
// id is stored and looked up under a contact-scoped "cid:peer#id" key, so two
// conversations sharing a stanza id never see each other's cached plaintext;
// "time:" and "payload:" keys carry their own scope, and a stanza id crafted
// to look like another contact's time key is scoped like any bare id.
#include <QCoreApplication>
#include <cstdio>
#include "omemocachekey.h"

static int failed = 0;
#define CHECK(cond,name) do { if(cond) printf("PASS  %s\n",name); else {printf("FAIL  %s\n",name); failed++;} } while(0)

int main(int argc, char **argv)
{
	QCoreApplication app(argc,argv);
	const Jid alice("alice@xmp.org"), bob("bob@xmp.org");

	CHECK(omemoCacheKey("payload:0f4c2a",bob)=="payload:0f4c2a",
		"payload keys are content-addressed and unchanged");
	CHECK(omemoCacheKey("time:alice@xmp.org#1000",alice)=="time:alice@xmp.org#1000",
		"a time key of the requested contact passes through");
	CHECK(omemoCacheKey("time:alice@xmp.org#1000",Jid::null)=="time:alice@xmp.org#1000",
		"a time key without a contact passes through");

	CHECK(omemoCacheKey("shared-1",alice)=="cid:alice@xmp.org#shared-1",
		"a bare id is scoped to the contact");
	CHECK(omemoCacheKey("shared-1",bob)=="cid:bob@xmp.org#shared-1",
		"the same bare id of another conversation has another key");
	CHECK(omemoCacheKey("shared-1",alice)!=omemoCacheKey("shared-1",bob),
		"two contacts sharing a stanza id never share a cache entry");
	CHECK(omemoCacheKey("shared-1",Jid("alice@xmp.org/laptop"))=="cid:alice@xmp.org#shared-1",
		"full and bare peer JIDs derive the same key");
	CHECK(omemoCacheKey("first",alice)!=omemoCacheKey("second",alice),
		"different ids of one contact have different keys");
	CHECK(omemoCacheKey("shared-1",Jid::null).isEmpty(),
		"a bare id without a peer has no key");

	// A stanza id crafted to look like another contact's time key must not
	// read that contact's entry: it is scoped like any bare id.
	CHECK(omemoCacheKey("time:bob@xmp.org#1000",alice)=="cid:alice@xmp.org#time:bob@xmp.org#1000",
		"a crafted foreign time key is scoped, not passed through");
	CHECK(omemoCacheKey("time:broken",alice)=="cid:alice@xmp.org#time:broken",
		"a malformed time key is scoped like a bare id");
	// The derivation is injective: a crafted composite-looking id is wrapped
	// once more instead of aliasing a real entry.
	CHECK(omemoCacheKey("cid:bob@xmp.org#secret",alice)=="cid:alice@xmp.org#cid:bob@xmp.org#secret",
		"a crafted composite-looking id is wrapped, not aliased");

	printf(failed ? "\n%d CHECK(S) FAILED\n" : "\nALL CHECKS PASSED\n",failed);
	return failed ? 1 : 0;
}
