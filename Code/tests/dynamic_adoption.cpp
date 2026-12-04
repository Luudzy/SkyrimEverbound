// AUD-NPC-01: a script-created actor's creator may only take over the server entity with its own description while it
// kept ownership the whole time.
#include <catch2/catch.hpp>

#include <DynamicAdoption.h>

using DynamicAdoption::Classify;
using DynamicAdoption::Facts;
using DynamicAdoption::Outcome;

TEST_CASE("Creator that kept ownership adopts its dynamic actor", "[dynamic.adoption]")
{
    // Same state as on the server, never released: the existing STAB-5 adoption.
    CHECK(Classify(Facts{false, false, false}) == Outcome::Adopt);
    // The owner reports the death of its own actor.
    CHECK(Classify(Facts{false, true, false}) == Outcome::Adopt);
    CHECK(Classify(Facts{true, true, false}) == Outcome::Adopt);
}

TEST_CASE("No registration resurrects a dead dynamic actor", "[dynamic.adoption]")
{
    // Also when the registrant still owns it (EVB-REV-NPC01-01 F1): the server answers as a replica and re-grants.
    CHECK(Classify(Facts{true, false, false}) == Outcome::KeepCanonical);
    CHECK(Classify(Facts{true, false, true}) == Outcome::KeepCanonical);
}

TEST_CASE("After a release the creator's description never replaces the server state", "[dynamic.adoption]")
{
    // Documented reproduction: A relinquishes, B kills and loots, A re-registers with the default inventory.
    CHECK(Classify(Facts{true, true, true}) == Outcome::KeepCanonical);
    // Alive on both sides: B may still have looted (pickpocket, trade) or damaged it; the report cannot be newer
    // (EVB-REV-NPC01-01 F2/F3). The flag is sticky, so a declined or crossed grant back to A changes nothing.
    CHECK(Classify(Facts{false, false, true}) == Outcome::KeepCanonical);
    CHECK(Classify(Facts{false, true, true}) == Outcome::KeepCanonical);
}
