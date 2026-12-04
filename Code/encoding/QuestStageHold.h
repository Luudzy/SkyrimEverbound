#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// Bookkeeping for the fragments of member quest stages a leader client applied while holding them (AUD-QST-01).
// Each applied stage adds one pending item per log entry; the engine reports each with TESQuestStageItemDoneEvent, and
// the next held stage only applies once none is pending. A completion can be lost (the runner refused it, the fragment
// never ran), and the server never re-sends the stages behind it, so pending items expire after a bounded wait without
// progress instead of holding the quest until it stops. The model is pure so it can be tested without the game.
//
// The wait is measured in progress time, not wall time (EVB-REV-QST01-01 F1): the caller advances it only on frames where
// scripts can run (never while the loading screen is up), and each frame counts for at most kMaxFrameAdvanceMs, so a
// load, a hitch, alt-tab or a debugger pause cannot expire a fragment that is merely late. Releasing early would apply a
// later stage before an earlier fragment ran, which is what the hold exists to prevent; waiting too long only delays.
namespace QuestStageHold
{
inline constexpr double kFragmentTimeoutMs = 30000.0;
inline constexpr double kMaxFrameAdvanceMs = 250.0;

struct PendingFragments
{
    std::vector<uint16_t> Items{};
    // Progress time since the last fragment was added or completed. Fractional, so frames shorter than a millisecond
    // still count (EVB-REV-QST01-02 N1).
    double WaitedMs{0.0};

    [[nodiscard]] bool Empty() const noexcept { return Items.empty(); }

    void Add(const uint16_t aStage, const uint32_t aCount)
    {
        if (aCount == 0)
            return;

        Items.insert(Items.end(), aCount, aStage);
        WaitedMs = 0.0;
    }

    // Returns false for a stage with no pending item (a stage this client did not apply, or a duplicate report).
    bool Complete(const uint16_t aStage)
    {
        const auto it = std::find(Items.begin(), Items.end(), aStage);
        if (it == Items.end())
            return false;

        Items.erase(it);
        WaitedMs = 0.0;
        return true;
    }

    // Counts one frame in which scripts could run. aFrameMs is clamped so one long frame cannot expire anything.
    // Non-finite or negative frame times count as 0.
    void Advance(const double aFrameMs) noexcept
    {
        if (Items.empty() || !std::isfinite(aFrameMs) || aFrameMs <= 0.0)
            return;

        WaitedMs += std::min(aFrameMs, kMaxFrameAdvanceMs);
    }

    // Once the wait passed without progress, drops every pending item and returns the distinct stages they belonged to
    // (for the log). Returns an empty list while still waiting.
    std::vector<uint16_t> Expire()
    {
        if (Items.empty() || WaitedMs < kFragmentTimeoutMs)
            return {};

        std::vector<uint16_t> stages = Items;
        std::sort(stages.begin(), stages.end());
        stages.erase(std::unique(stages.begin(), stages.end()), stages.end());
        Items.clear();
        WaitedMs = 0.0;
        return stages;
    }
};
} // namespace QuestStageHold
