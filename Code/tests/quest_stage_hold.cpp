// AUD-QST-01: a lost fragment completion must not hold a quest's later member stages forever, and a fragment that is only
// late (loading screen, hitch) must not be expired (EVB-REV-QST01-01 F1).
#include <catch2/catch.hpp>

#include <QuestStageHold.h>

#include <vector>

using QuestStageHold::kFragmentTimeoutMs;
using QuestStageHold::kMaxFrameAdvanceMs;
using QuestStageHold::PendingFragments;

namespace
{
void AdvanceFrames(PendingFragments& aPending, uint64_t aFrames, uint64_t aFrameMs)
{
    for (uint64_t i = 0; i < aFrames; ++i)
        aPending.Advance(aFrameMs);
}
} // namespace

TEST_CASE("Applied stage waits for each of its fragments", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 2);
    REQUIRE_FALSE(pending.Empty());
    REQUIRE(pending.Complete(10));
    REQUIRE_FALSE(pending.Empty());
    REQUIRE(pending.Complete(10));
    REQUIRE(pending.Empty());
    // A stage without log entries adds nothing to wait for.
    pending.Add(20, 0);
    REQUIRE(pending.Empty());
}

TEST_CASE("Completion for a stage that is not pending is ignored", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 1);
    REQUIRE_FALSE(pending.Complete(30));
    REQUIRE(pending.Items.size() == 1);
    REQUIRE(pending.Complete(10));
    // A duplicate report after the item was consumed changes nothing.
    REQUIRE_FALSE(pending.Complete(10));
    REQUIRE(pending.Empty());
}

TEST_CASE("A lost completion is released after the deadline of play time", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 1);
    pending.Add(12, 2);
    AdvanceFrames(pending, kFragmentTimeoutMs / 10 - 1, 10);
    REQUIRE(pending.Expire().empty());
    REQUIRE(pending.Items.size() == 3);
    pending.Advance(10);
    REQUIRE(pending.Expire() == std::vector<uint16_t>{10, 12});
    REQUIRE(pending.Empty());
    // Nothing to expire once empty, and an empty hold does not accumulate wait.
    AdvanceFrames(pending, 1000, kMaxFrameAdvanceMs);
    REQUIRE(pending.WaitedMs == 0);
    REQUIRE(pending.Expire().empty());
}

TEST_CASE("Long frames count for at most the per-frame cap", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 1);
    // A 60 s loading hitch in one frame, then a few more long frames: far from the deadline.
    pending.Advance(60000);
    AdvanceFrames(pending, 10, 5000);
    REQUIRE(pending.WaitedMs == 11 * kMaxFrameAdvanceMs);
    REQUIRE(pending.Expire().empty());
    REQUIRE_FALSE(pending.Empty());
}

TEST_CASE("Frames not advanced (loading screen) never expire a pending fragment", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 1);
    AdvanceFrames(pending, kFragmentTimeoutMs / 10 - 1, 10);
    // The caller skips Advance while loading: any number of loading frames changes nothing.
    REQUIRE(pending.Expire().empty());
    REQUIRE(pending.Complete(10));
    REQUIRE(pending.Empty());
}

TEST_CASE("Progress restarts the wait", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 3);
    AdvanceFrames(pending, kFragmentTimeoutMs / 10 - 1, 10);
    REQUIRE(pending.Complete(10));
    REQUIRE(pending.WaitedMs == 0);
    AdvanceFrames(pending, kFragmentTimeoutMs / 10 - 1, 10);
    REQUIRE(pending.Expire().empty());
    pending.Add(11, 1);
    AdvanceFrames(pending, kFragmentTimeoutMs / 10 - 1, 10);
    REQUIRE(pending.Expire().empty());
    pending.Advance(10);
    REQUIRE(pending.Expire() == std::vector<uint16_t>{10, 11});
    REQUIRE(pending.Empty());
}
