// AUD-QST-01: a lost fragment completion must not hold a quest's later member stages forever, and a fragment that is only
// late (loading screen, hitch) must not be expired (EVB-REV-QST01-01 F1).
#include <catch2/catch.hpp>

#include <QuestStageHold.h>

#include <limits>
#include <vector>

using QuestStageHold::kFragmentTimeoutMs;
using QuestStageHold::kMaxFrameAdvanceMs;
using QuestStageHold::PendingFragments;

namespace
{
void AdvanceFrames(PendingFragments& aPending, uint64_t aFrames, double aFrameMs)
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
    AdvanceFrames(pending, 2999, 10.0);
    REQUIRE(pending.Expire().empty());
    REQUIRE(pending.Items.size() == 3);
    pending.Advance(10.0);
    REQUIRE(pending.Expire() == std::vector<uint16_t>{10, 12});
    REQUIRE(pending.Empty());
    // Nothing to expire once empty, and an empty hold does not accumulate wait.
    AdvanceFrames(pending, 1000, kMaxFrameAdvanceMs);
    REQUIRE(pending.WaitedMs == 0.0);
    REQUIRE(pending.Expire().empty());
}

TEST_CASE("Long frames count for at most the per-frame cap", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 1);
    // A 60 s loading hitch in one frame, then a few more long frames: far from the deadline.
    pending.Advance(60000.0);
    AdvanceFrames(pending, 10, 5000.0);
    REQUIRE(pending.WaitedMs == 11 * kMaxFrameAdvanceMs);
    REQUIRE(pending.Expire().empty());
    REQUIRE_FALSE(pending.Empty());
}

TEST_CASE("Sub-millisecond frames still reach the deadline", "[quest.hold]")
{
    // EVB-REV-QST01-02 N1: at more than 1000 fps a whole-millisecond clock never advanced and the stall came back.
    PendingFragments pending;
    pending.Add(10, 1);
    AdvanceFrames(pending, 59000, 0.5); // 29.5 s at 2000 fps
    REQUIRE(pending.Expire().empty());
    AdvanceFrames(pending, 1000, 0.5);
    REQUIRE(pending.Expire() == std::vector<uint16_t>{10});
}

TEST_CASE("Invalid frame times do not advance the wait", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 1);
    pending.Advance(-5.0);
    pending.Advance(0.0);
    pending.Advance(std::numeric_limits<double>::quiet_NaN());
    pending.Advance(std::numeric_limits<double>::infinity());
    REQUIRE(pending.WaitedMs == 0.0);
}

TEST_CASE("Progress restarts the wait", "[quest.hold]")
{
    PendingFragments pending;
    pending.Add(10, 3);
    AdvanceFrames(pending, 2999, 10.0);
    REQUIRE(pending.Complete(10));
    REQUIRE(pending.WaitedMs == 0.0);
    AdvanceFrames(pending, 2999, 10.0);
    REQUIRE(pending.Expire().empty());
    pending.Add(11, 1);
    AdvanceFrames(pending, 2999, 10.0);
    REQUIRE(pending.Expire().empty());
    pending.Advance(10.0);
    REQUIRE(pending.Expire() == std::vector<uint16_t>{10, 11});
    REQUIRE(pending.Empty());
}

TEST_CASE("Completed RunOnce quests ignore remote Started and StageUpdate packets (96eff8c7)", "[quest.hold]")
{
    using QuestStageHold::ShouldDropHeldStages;
    using QuestStageHold::ShouldIgnoreCompletedRunOnceUpdate;

    // Completed RunOnce quest ignores Started/StageUpdate so rewards are not duplicated.
    CHECK(ShouldIgnoreCompletedRunOnceUpdate(true, true, true));
    // Stopped packets still pass through; incomplete or repeatable quests remain unaffected.
    CHECK_FALSE(ShouldIgnoreCompletedRunOnceUpdate(false, true, true));
    CHECK_FALSE(ShouldIgnoreCompletedRunOnceUpdate(true, false, true));
    CHECK_FALSE(ShouldIgnoreCompletedRunOnceUpdate(true, true, false));
    CHECK_FALSE(ShouldIgnoreCompletedRunOnceUpdate(true, false, false));

    // EVB-REV-BATCH-A-01 F2: held member stages must be dropped when the quest is missing, stopped,
    // or a RunOnce quest that became Completed locally even while still enabled (not yet stopped).
    CHECK(ShouldDropHeldStages(true, false, false, false));
    CHECK(ShouldDropHeldStages(false, true, false, false));
    CHECK(ShouldDropHeldStages(false, false, true, true));
    CHECK_FALSE(ShouldDropHeldStages(false, false, true, false));
    CHECK_FALSE(ShouldDropHeldStages(false, false, false, true));
    CHECK_FALSE(ShouldDropHeldStages(false, false, false, false));
}
