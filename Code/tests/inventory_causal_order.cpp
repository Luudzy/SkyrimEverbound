#include <EncodingPch.h>
#include <InventoryCausalOrder.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/ServerMessageFactory.h>
#include <SendBuffer.h>
#include <TiltedCore/ViewBuffer.hpp>
#include <catch2/catch.hpp>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "../client/Services/InventoryMutation.h"

namespace
{
template<class TFactory, class TMessage>
auto RoundTrip(const TMessage& acMessage, size_t aTruncate = 0)
{
    const SendBuffer::PacketBuffer packed(acMessage, *TiltedPhoques::Allocator::GetDefault(), 4096);
    REQUIRE(packed.IsComplete());
    TiltedPhoques::ViewBuffer view(packed.GetData() + 1, packed.Size() - 1 - aTruncate);
    TiltedPhoques::Buffer::Reader reader(&view);
    return TFactory{}.Extract(reader);
}
}

TEST_CASE("Causal inventory snapshots and receipts use explicit opcodes", "[encoding.inventory]")
{
    NotifyInventorySnapshot legacy;
    legacy.ServerId = 0x101u;
    legacy.OwnershipEpoch = 2;
    legacy.Cookie = 901;
    legacy.Revision = 7;
    const auto pLegacy = RoundTrip<ServerMessageFactory>(legacy);
    REQUIRE(pLegacy);
    REQUIRE(pLegacy->GetOpcode() == kNotifyInventorySnapshot);
    REQUIRE(static_cast<const NotifyInventorySnapshot&>(*pLegacy).Cookie == 901);

    NotifyCausalInventoryCorrection correction;
    correction.ServerId = 0; // first ECS index can be zero
    correction.OwnershipEpoch = 3;
    correction.Revision = 9;
    Inventory::Entry gold{};
    gold.BaseId = {0, 0xFu};
    gold.Count = 15;
    correction.CurrentInventory.Entries.push_back(gold);
    REQUIRE_FALSE(RoundTrip<ServerMessageFactory>(correction));
    correction.AckOperationId = UINT64_MAX;
    const auto pDecoded = RoundTrip<ServerMessageFactory>(correction);
    REQUIRE(pDecoded);
    REQUIRE(pDecoded->GetOpcode() == kNotifyCausalInventoryCorrection);
    const auto& decoded = static_cast<const NotifyCausalInventoryCorrection&>(*pDecoded);
    REQUIRE(decoded.AckOperationId == correction.AckOperationId);
    REQUIRE(decoded.ServerId == correction.ServerId);
    REQUIRE(decoded.OwnershipEpoch == correction.OwnershipEpoch);
    REQUIRE(decoded.Revision == correction.Revision);
    REQUIRE(decoded.Cookie == 0);
    REQUIRE(decoded.CurrentInventory == correction.CurrentInventory);
    REQUIRE_FALSE(RoundTrip<ServerMessageFactory>(correction, 1));

    InventoryCorrectionApplied receipt;
    receipt.ServerId = correction.ServerId;
    receipt.OwnershipEpoch = correction.OwnershipEpoch;
    REQUIRE_FALSE(RoundTrip<ClientMessageFactory>(receipt));
    receipt.OperationId = correction.AckOperationId;
    const auto pReceipt = RoundTrip<ClientMessageFactory>(receipt);
    REQUIRE(pReceipt);
    REQUIRE(pReceipt->GetOpcode() == kInventoryCorrectionApplied);
    REQUIRE(static_cast<const InventoryCorrectionApplied&>(*pReceipt).OperationId == correction.AckOperationId);
    CHECK(static_cast<const InventoryCorrectionApplied&>(*pReceipt).Revision == 0);
    REQUIRE_FALSE(RoundTrip<ClientMessageFactory>(receipt, 1));

    receipt.Revision = 513;
    const auto pRevisionReceipt = RoundTrip<ClientMessageFactory>(receipt);
    REQUIRE(pRevisionReceipt);
    CHECK(static_cast<const InventoryCorrectionApplied&>(*pRevisionReceipt).Revision == 513);
    REQUIRE_FALSE(RoundTrip<ClientMessageFactory>(receipt, 1));
}

TEST_CASE("Only the last admitted revision can close an outstanding revisioned correction", "[encoding.inventory]")
{
    using namespace InventoryCausalOrder;
    using Queue = PendingCorrections;
    Queue queue;
    auto now = Queue::Clock::time_point{};
    constexpr Target cTarget{42, 0};
    constexpr uint64_t cOperation = 9;
    uint64_t revision = 11;
    bool admit = true;
    unsigned int submissions = 0;
    const auto resolve = [&](Target) { return Queue::Resolution<uint64_t>::Ready(revision); };
    const auto send = [&](const Queue::Entry&, uint64_t aRevision)
    {
        ++submissions;
        return admit ? aRevision : 0;
    };
    const auto drop = [](const Queue::Entry&, Queue::DropReason) { FAIL("admitted revision should be confirmed"); };

    REQUIRE(queue.Track(cTarget, cOperation, true, now, drop));
    queue.Update(now, resolve, send, drop);
    REQUIRE(submissions == 1);

    ++revision;
    admit = false;
    now += Queue::kRetryInterval;
    queue.Update(now, resolve, send, drop);
    REQUIRE(submissions == 2);

    admit = true;
    now += Queue::kRetryInterval;
    queue.Update(now, resolve, send, drop);
    REQUIRE(submissions == 3);
    queue.Confirm(cTarget, cOperation, revision - 1);

    now += Queue::kRetryInterval;
    queue.Update(now, resolve, send, drop);
    REQUIRE(submissions == 4);
    queue.Confirm(cTarget, cOperation, revision);
    queue.Update(now + Queue::kRetention, resolve, send, drop);
    REQUIRE(submissions == 4);
}

TEST_CASE("Pending inventory corrections respect epoch, receipts, capacity and retry budget", "[encoding.inventory]")
{
    using namespace InventoryCausalOrder;
    PendingCorrections queue;
    auto now = PendingCorrections::Clock::time_point{};
    constexpr Target cFirst{0, 1};
    constexpr Target cSecond{1, 2};
    const int inventory = 42;
    uint32_t currentEpoch = 1;
    auto resolve = [&](Target aBinding)
    {
        using Resolution = PendingCorrections::Resolution<int>;
        return aBinding.ServerId != cFirst.ServerId || aBinding.Epoch == currentEpoch
            ? Resolution::Ready(inventory)
            : Resolution::Missing();
    };
    std::vector<PendingCorrections::Entry> sent;
    const auto send = [&](const PendingCorrections::Entry& acEntry, int)
    {
        sent.push_back(acEntry);
        return true;
    };
    const auto drop = [](const PendingCorrections::Entry&, PendingCorrections::DropReason) {};
    auto update = [&] { queue.Update(now, resolve, send, drop); };

    REQUIRE(queue.Track(cFirst, 1, true, now, drop));
    REQUIRE(queue.Track(cSecond, 2, true, now, drop));
    REQUIRE(queue.Track(cSecond, 3, true, now, drop));
    update();
    update();
    REQUIRE(sent.size() == 1);
    REQUIRE(sent.back().OperationId == 1);
    queue.Confirm(cSecond, 3); // no correction for this binding has been sent
    now += std::chrono::seconds(1);
    update();
    REQUIRE(sent.size() == 2);
    REQUIRE(sent.back().OperationId == 3);
    queue.Confirm(cSecond, 3);

    REQUIRE(queue.Track(cFirst, 4, false, now, drop)); // unclamped edit after a correction was sent
    queue.Confirm(cFirst, 1);
    for (uint8_t i = 1; i <= PendingCorrections::kMaxAttempts; ++i)
    {
        now += PendingCorrections::kRetryInterval;
        update();
        REQUIRE(sent.size() == 2 + i);
        REQUIRE(sent.back().OperationId == 4);
        REQUIRE(sent.back().Attempts == i - 1);
        REQUIRE(queue.Track(cFirst, 4, true, now, drop)); // repeating the same op cannot replenish attempts
    }
    now += std::chrono::seconds(1);
    update();
    REQUIRE(sent.size() == 2 + PendingCorrections::kMaxAttempts);

    REQUIRE(queue.Track(cFirst, 5, true, now, drop));
    currentEpoch = 2;
    REQUIRE(queue.Track({0, 2}, 6, true, now, drop));
    update();
    REQUIRE(sent.back().OperationId == 6);
    REQUIRE(sent.back().Binding.Epoch == 2);

    PendingCorrections reconnected;
    REQUIRE(reconnected.Track({0, 2}, 1, true, now, drop));
    reconnected.Update(now, resolve, send, drop);
    REQUIRE(sent.back().OperationId == 1);
    for (uint32_t i = 1; i < PendingCorrections::kCapacity; ++i)
        REQUIRE(reconnected.Track({i, 2}, 1, true, now, drop));
    REQUIRE_FALSE(reconnected.Track({99, 2}, 1, true, now, drop));
    now += PendingCorrections::kRetention;
    reconnected.Update(now, resolve, [&](auto, int) { FAIL("expired correction sent"); return false; }, drop);
    REQUIRE(reconnected.Track({99, 2}, 1, true, now, drop));
}


TEST_CASE("Full correction queue fits every retry into the retention window", "[encoding.inventory]")
{
    using namespace InventoryCausalOrder;
    using Queue = PendingCorrections;
    Queue queue;
    auto now = Queue::Clock::time_point{};
    std::vector<Queue::Entry> sent;
    std::vector<Queue::DropReason> drops;
    const int inventory = 0;
    const auto resolve = [&](Target) { return Queue::Resolution<int>::Ready(inventory); };
    const auto send = [&](const Queue::Entry& acEntry, int)
    {
        sent.push_back(acEntry);
        return true;
    };
    const auto drop = [&](const Queue::Entry&, Queue::DropReason aReason) { drops.push_back(aReason); };

    for (uint32_t i = 0; i < Queue::kCapacity; ++i)
        REQUIRE(queue.Track({i, 1}, i + 1u, true, now, drop));
    REQUIRE_FALSE(queue.Track({99, 1}, 100, true, now, drop));

    for (uint8_t attempt = 1; attempt <= Queue::kMaxAttempts; ++attempt)
    {
        for (uint32_t id = 0; id < Queue::kCapacity; ++id)
        {
            const auto before = sent.size();
            REQUIRE(now.time_since_epoch() < Queue::kRetention);
            queue.Update(now, resolve, send, drop);
            REQUIRE(sent.size() == before + 1);
            REQUIRE(sent.back().Binding.ServerId == id);
            REQUIRE(sent.back().Attempts == attempt - 1);
            queue.Update(now, resolve, send, drop);
            REQUIRE(sent.size() == before + 1);
            now += Queue::kSendInterval;
        }
    }
    REQUIRE(drops.empty());

    REQUIRE(queue.Track({99, 1}, 100, true, now, drop));
    REQUIRE(drops.size() == 1);
    REQUIRE(drops.front() == Queue::DropReason::Reclaimed);
    queue.Update(now, resolve, send, drop);
    REQUIRE(sent.size() == Queue::kCapacity * Queue::kMaxAttempts + 1);
    REQUIRE(sent.back().Binding.ServerId == 99);
}

TEST_CASE("Correction expiry is observed and a failed legacy submission is retried", "[encoding.inventory]")
{
    using namespace InventoryCausalOrder;
    using Queue = PendingCorrections;
    Queue queue;
    auto now = Queue::Clock::time_point{};
    std::vector<Queue::Entry> expired;
    const auto drop = [&](const Queue::Entry& acEntry, Queue::DropReason aReason)
    {
        REQUIRE(aReason == Queue::DropReason::Expired);
        expired.push_back(acEntry);
    };
    const int inventory = 0;
    const auto resolve = [&](Target) { return Queue::Resolution<int>::Ready(inventory); };

    REQUIRE(queue.Track({42, 1}, 0, true, now, drop));
    REQUIRE(queue.Track({43, 1}, 2, true, now, drop));
    queue.Update(now, resolve, [&](const Queue::Entry& acEntry, int)
    {
        REQUIRE(acEntry.Binding.ServerId == 42);
        return false;
    }, drop);
    now += Queue::kSendInterval;
    queue.Update(now, resolve, [&](const Queue::Entry& acEntry, int)
    {
        REQUIRE(acEntry.Binding.ServerId == 43);
        return true;
    }, drop);
    queue.Confirm({43, 1}, 2);
    now = Queue::Clock::time_point{} + Queue::kRetryInterval;
    queue.Update(now, resolve, [&](const Queue::Entry& acEntry, int)
    {
        REQUIRE(acEntry.Binding.ServerId == 42);
        REQUIRE(acEntry.Attempts == 0);
        return true;
    }, drop);

    REQUIRE(queue.Track({44, 1}, 3, true, now, drop));
    now += Queue::kRetention;
    REQUIRE(queue.Track({45, 1}, 4, true, now, drop));
    REQUIRE(expired.size() == 1);
    REQUIRE(expired.front().Binding.ServerId == 44);
    REQUIRE(expired.front().Attempts == 0);
}

TEST_CASE("Refused corrections remain eligible and cannot be acknowledged before admission", "[encoding.inventory]")
{
    using namespace InventoryCausalOrder;
    using Queue = PendingCorrections;
    Queue queue;
    auto now = Queue::Clock::time_point{};
    constexpr Target cBinding{42, 1};
    constexpr uint64_t cOperation = 9;
    const int inventory = 42;
    const auto resolve = [&](Target) { return Queue::Resolution<int>::Ready(inventory); };
    const auto drop = [](const Queue::Entry&, Queue::DropReason) { FAIL("confirmed correction should not expire"); };
    unsigned int calls = 0;
    const auto send = [&](const Queue::Entry&, int) { return ++calls > Queue::kMaxAttempts; };
    REQUIRE(queue.Track(cBinding, cOperation, true, now, drop));

    for (unsigned int i = 0; i < Queue::kMaxAttempts; ++i)
    {
        queue.Update(now, resolve, send, drop);
        REQUIRE(calls == i + 1);
        queue.Confirm(cBinding, cOperation);
        now += Queue::kRetryInterval;
    }

    queue.Update(now, resolve, send, drop);
    REQUIRE(calls == Queue::kMaxAttempts + 1);
    queue.Confirm(cBinding, cOperation);
    queue.Update(now + Queue::kRetention, resolve, send, drop);
    REQUIRE(calls == Queue::kMaxAttempts + 1);
}

TEST_CASE("A temporarily unready client retains a correction retry", "[encoding.inventory]")
{
    using namespace InventoryCausalOrder;
    using Queue = PendingCorrections;
    Queue queue;
    auto now = Queue::Clock::time_point{};
    const int inventory = 42;
    const auto resolve = [&](Target) { return Queue::Resolution<int>::Ready(inventory); };
    const auto drop = [](const Queue::Entry&, Queue::DropReason) { FAIL("still active correction dropped"); };
    bool targetInRange = false;
    const auto resolveWithRange = [&](Target)
    {
        using Resolution = Queue::Resolution<int>;
        return targetInRange ? resolve({}) : Resolution::TemporarilyUnavailable();
    };
    unsigned int sent = 0;
    const auto send = [&](const Queue::Entry& acEntry, int)
    {
        REQUIRE(acEntry.OperationId == 1);
        ++sent;
        return true;
    };
    REQUIRE(queue.Track({42, 1}, 1, true, now, drop));
    queue.Update(now, resolveWithRange, send, drop);
    REQUIRE(sent == 0);
    targetInRange = true;
    queue.Update(now, resolveWithRange, send, drop);
    for (unsigned int i = 0; i < 12; ++i)
    {
        now += Queue::kSendInterval;
        queue.Update(now, resolve, send, drop);
    }
    REQUIRE(sent == 1);
    now = Queue::Clock::time_point{} + Queue::kRetryInterval;
    queue.Update(now, resolve, send, drop);
    REQUIRE(sent == 2);
    queue.Confirm({42, 1}, 1);
    now += Queue::kRetryInterval;
    queue.Update(now, resolve, send, drop);
    REQUIRE(sent == 2);
}

TEST_CASE("Inventory snapshot coverage preserves local captures across application, rebind and reconnect", "[encoding.inventory]")
{
    InventoryMutation::Tracker tracker;
    InventoryBindingState binding;
    constexpr uint64_t cSession = 9;
    constexpr uint32_t cForm = 42;
    Inventory::Entry item{};
    item.Count = 1;
    auto enqueue = [&](InventoryChangeEvent aEvent)
    {
        binding.LastSentOperation = aEvent.OperationId;
        return true;
    };
    {
        InventoryMutation::Tracker::Capture capture;
        tracker.Begin(capture, cSession, {cForm, item}, enqueue);
        REQUIRE(binding.CanApply(binding.LastSentOperation));
        REQUIRE_FALSE(tracker.Covers(cSession, cForm, binding.LastSentOperation, binding.CreatedAt));
    }
    const uint64_t cOldOperation = binding.LastSentOperation;
    REQUIRE(tracker.Covers(cSession, cForm, cOldOperation, binding.CreatedAt));
    {
        InventoryMutation::Tracker::Capture capture;
        // Another local edit is already captured but its request has not been sent.
        tracker.Begin(capture, cSession, {cForm, item}, [](auto) { return true; });
    }
    REQUIRE_FALSE(tracker.Covers(cSession, cForm, cOldOperation, binding.CreatedAt));

    {
        InventoryMutation::Tracker::Capture capture;
        tracker.Begin(capture, cSession, {cForm, item}, [](auto) { return false; });
    }
    {
        InventoryMutation::Tracker::Capture capture;
        tracker.Begin(capture, cSession, {cForm, item}, enqueue);
    }
    REQUIRE_FALSE(tracker.Covers(cSession, cForm, binding.LastSentOperation, binding.CreatedAt));

    InventoryBindingState rebound;
    REQUIRE_FALSE(rebound.CanApply(binding.LastSentOperation));
    REQUIRE(binding.LastSentOperation < rebound.CreatedAt);
    REQUIRE(tracker.Covers(cSession, cForm, rebound.CreatedAt, rebound.CreatedAt));
    {
        InventoryMutation::Tracker::Capture capture;
        tracker.Begin(capture, cSession + 1, {cForm, item}, enqueue);
    }
    {
        InventoryMutation::Tracker::Capture late;
        tracker.Begin(late, cSession, {cForm, item}, [](auto) { FAIL("closed session capture queued"); return false; });
    }
    REQUIRE_FALSE(tracker.Covers(cSession, cForm, cOldOperation));
    REQUIRE(tracker.Covers(cSession + 1, cForm, binding.LastSentOperation));
}

TEST_CASE("A held correction fence keeps local edits of the same form out of the replacement", "[encoding.inventory]")
{
    using namespace std::chrono_literals;
    // Long bound: the producer must be released by the fence, never by the timeout.
    InventoryMutation::Tracker tracker(10s);
    constexpr uint64_t cSession = 4;
    constexpr uint32_t cForm = 77;
    constexpr uint32_t cOtherForm = 78;
    Inventory::Entry item{};
    item.Count = 1;

    uint64_t lastSent = 0;
    {
        InventoryMutation::Tracker::Capture capture;
        tracker.Begin(capture, cSession, {cForm, item}, [&](InventoryChangeEvent aEvent) { lastSent = aEvent.OperationId; return true; });
    }
    REQUIRE(lastSent != 0);

    // A capture in flight or an unsent newer edit refuses the fence; a stale ACK refuses it too.
    {
        InventoryMutation::Tracker::Capture inFlight;
        uint64_t unused = 0;
        tracker.Begin(inFlight, cSession, {cForm, item}, [&](InventoryChangeEvent aEvent) { unused = aEvent.OperationId; return true; });
        REQUIRE_FALSE(tracker.TryFence(cSession, cForm, unused, 0));
        lastSent = unused;
    }
    REQUIRE_FALSE(tracker.TryFence(cSession, cForm, lastSent - 1, 0));

    auto fence = tracker.TryFence(cSession, cForm, lastSent, 0);
    REQUIRE(fence);
    REQUIRE_FALSE(tracker.TryFence(cSession, cOtherForm, 0, 0)); // one fence at a time

    // An edit of another form on another thread is not delayed.
    {
        std::atomic<bool> done{false};
        std::thread other([&] {
            InventoryMutation::Tracker::Capture capture;
            tracker.Begin(capture, cSession, {cOtherForm, item}, [](auto) { return true; });
            done = true;
        });
        other.join();
        REQUIRE(done);
    }

    // An edit of the fenced form on another thread waits until the replacement is decided.
    std::atomic<bool> enqueued{false};
    std::atomic<uint64_t> producerOperation{0};
    std::thread producer([&] {
        InventoryMutation::Tracker::Capture capture;
        tracker.Begin(capture, cSession, {cForm, item}, [&](InventoryChangeEvent aEvent) {
            producerOperation = aEvent.OperationId;
            enqueued = true;
            return true;
        });
    });
    // Handshake: wait until the producer is blocked on the fence (bounded so a regression cannot hang the suite).
    const auto cDeadline = std::chrono::steady_clock::now() + 5s;
    while (tracker.FenceWaiters() == 0 && !enqueued && std::chrono::steady_clock::now() < cDeadline)
        std::this_thread::yield();
    // CHECK, not REQUIRE: the producer thread must still be joined when an assertion fails.
    CHECK(tracker.FenceWaiters() == 1);
    CHECK_FALSE(enqueued);
    // While fenced, the coverage used for the receipt still holds: nothing of this form started after the check.
    CHECK(tracker.Covers(cSession, cForm, lastSent));
    CHECK_FALSE(fence.Breached());
    fence.Release();
    producer.join();
    REQUIRE(enqueued);
    REQUIRE(producerOperation > lastSent);
    REQUIRE_FALSE(tracker.Covers(cSession, cForm, lastSent));

    const auto cStats = tracker.GetFenceStats();
    CHECK(cStats.Timeouts == 0);
    CHECK(cStats.Holds == 1);
    CHECK(cStats.Waits == 1);
    CHECK(cStats.MaxWaitUs >= cStats.P99WaitUs);
    CHECK(cStats.MaxHoldUs >= cStats.P99HoldUs);
}

TEST_CASE("The fence owner's own edits of the fenced form never wait", "[encoding.inventory]")
{
    using namespace std::chrono_literals;
    InventoryMutation::Tracker tracker(10s);
    constexpr uint64_t cSession = 6;
    constexpr uint32_t cForm = 120;
    Inventory::Entry item{};
    item.Count = 1;

    auto fence = tracker.TryFence(cSession, cForm, 0, 0);
    REQUIRE(fence);
    const auto cStart = std::chrono::steady_clock::now();
    {
        // A nested hook on the update thread during the replacement, same form: captured and stamped at once.
        InventoryMutation::Tracker::Capture nested;
        uint64_t stamped = 0;
        tracker.Begin(nested, cSession, {cForm, item}, [&](InventoryChangeEvent aEvent) { stamped = aEvent.OperationId; return true; });
        CHECK(stamped != 0);
        InventoryMutation::Tracker::Capture uncaptured;
        tracker.AwaitFence(uncaptured, cForm);
    }
    CHECK(std::chrono::steady_clock::now() - cStart < 1s);
    CHECK(tracker.GetFenceStats().Waits == 0);
    CHECK_FALSE(fence.Breached());
    // The nested stamp is newer than the fenced ACK: that replacement can no longer be acknowledged.
    CHECK_FALSE(tracker.Covers(cSession, cForm, 0));
}

TEST_CASE("Unstamped native edits in flight keep the form uncovered", "[encoding.inventory]")
{
    InventoryMutation::Tracker tracker;
    constexpr uint64_t cSession = 7;
    constexpr uint32_t cForm = 140;
    Inventory::Entry item{};
    item.Count = 1;

    // An uncaptured edit (no ownership token) that passed an unheld fence is still running.
    {
        InventoryMutation::Tracker::Capture uncaptured;
        tracker.AwaitFence(uncaptured, cForm);
        CHECK_FALSE(tracker.Covers(cSession, cForm, 0));
        CHECK_FALSE(tracker.TryFence(cSession, cForm, 0, 0));
        {
            InventoryMutation::Tracker::Capture second;
            tracker.AwaitFence(second, cForm);
        }
        CHECK_FALSE(tracker.TryFence(cSession, cForm, 0, 0)); // still one edit in flight
    }
    CHECK(tracker.Covers(cSession, cForm, 0));
    CHECK(tracker.TryFence(cSession, cForm, 0, 0));

    // Begin's early returns (empty count, stale session) run their native edit without a stamp too.
    {
        Inventory::Entry empty{};
        InventoryMutation::Tracker::Capture zero;
        bool enqueued = false;
        tracker.Begin(zero, cSession, {cForm, empty}, [&](auto) { enqueued = true; return true; });
        CHECK_FALSE(enqueued);
        CHECK_FALSE(tracker.TryFence(cSession, cForm, 0, 0));
    }
    CHECK(tracker.TryFence(cSession, cForm, 0, 0));

    // Advance the tracker to cSession with a stamped edit, then run an edit captured in the previous session.
    uint64_t stamp = 0;
    {
        InventoryMutation::Tracker::Capture current;
        tracker.Begin(current, cSession, {cForm, item}, [&](InventoryChangeEvent aEvent) { stamp = aEvent.OperationId; return true; });
    }
    REQUIRE(stamp != 0);
    REQUIRE(tracker.Covers(cSession, cForm, stamp));
    {
        InventoryMutation::Tracker::Capture stale;
        bool enqueued = false;
        tracker.Begin(stale, cSession - 1, {cForm, item}, [&](auto) { enqueued = true; return true; });
        CHECK_FALSE(enqueued);
        CHECK_FALSE(tracker.Covers(cSession, cForm, stamp));
        CHECK_FALSE(tracker.TryFence(cSession, cForm, stamp, 0));
    }
    CHECK(tracker.Covers(cSession, cForm, stamp));
    // Another form is unaffected throughout.
    InventoryMutation::Tracker::Capture other;
    tracker.AwaitFence(other, cForm + 1);
    CHECK(tracker.Covers(cSession, cForm, stamp));
}

TEST_CASE("A fence wait that times out withholds the receipt", "[encoding.inventory]")
{
    using namespace std::chrono_literals;
    InventoryMutation::Tracker tracker(20ms);
    constexpr uint64_t cSession = 5;
    constexpr uint32_t cForm = 91;
    Inventory::Entry item{};
    item.Count = 2;

    {
        auto fence = tracker.TryFence(cSession, cForm, 0, 0);
        REQUIRE(fence);
        std::atomic<bool> enqueued{false};
        std::thread producer([&] {
            InventoryMutation::Tracker::Capture capture;
            tracker.Begin(capture, cSession, {cForm, item}, [&](auto) { enqueued = true; return true; });
        });
        producer.join(); // returns after the bound although the fence is still held
        REQUIRE(enqueued);
        REQUIRE(fence.Breached());
        REQUIRE(tracker.GetFenceStats().Timeouts == 1);
        REQUIRE_FALSE(tracker.Covers(cSession, cForm, 0));
    }

    // An uncaptured native edit (no ownership token) also breaches the fence after the bound.
    uint64_t lastSent = 0;
    {
        InventoryMutation::Tracker::Capture capture;
        tracker.Begin(capture, cSession, {cForm, item}, [&](InventoryChangeEvent aEvent) { lastSent = aEvent.OperationId; return true; });
    }
    auto fence = tracker.TryFence(cSession, cForm, lastSent, 0);
    REQUIRE(fence);
    REQUIRE_FALSE(fence.Breached()); // a new fence starts clean
    std::thread uncaptured([&] {
        InventoryMutation::Tracker::Capture capture;
        tracker.AwaitFence(capture, cForm);
    });
    uncaptured.join();
    REQUIRE(fence.Breached());
    REQUIRE(tracker.Covers(cSession, cForm, lastSent)); // coverage alone would have acknowledged
    const auto cStats = tracker.GetFenceStats();
    REQUIRE(cStats.Timeouts == 2);
    CHECK(cStats.Waits == 2);
    CHECK(cStats.MaxWaitUs >= 20000);
}

TEST_CASE("Local changes without a stamp are an invariant violation, not a silent stale drop", "[encoding.inventory]")
{
    using InventoryCausalOrder::AdmitLocalChange;
    using InventoryCausalOrder::ChangeAdmission;
    // A producer that bypasses InventoryMutation (base PlayerCharacter::PickUpObject did) leaves OperationId at 0.
    CHECK(AdmitLocalChange(0, 0) == ChangeAdmission::Unstamped);
    CHECK(AdmitLocalChange(0, 7) == ChangeAdmission::Unstamped);
    CHECK(AdmitLocalChange(7, 7) == ChangeAdmission::Stale);
    CHECK(AdmitLocalChange(6, 7) == ChangeAdmission::Stale);
    CHECK(AdmitLocalChange(8, 7) == ChangeAdmission::Send);
    CHECK(AdmitLocalChange(1, 0) == ChangeAdmission::Send);
}

TEST_CASE("Quest-preserving replacement is verified on what native application can produce", "[encoding.inventory]")
{
    const auto entry = [](uint32_t aBase, int32_t aCount, bool aQuest = false)
    {
        Inventory::Entry e{};
        e.BaseId = GameId(1, aBase);
        e.Count = aCount;
        e.IsQuestItem = aQuest;
        return e;
    };

    // Native before: a quest stack of 0xA (protected base), an ordinary stack of 0xA and gold.
    Inventory before;
    before.Entries = {entry(0xA, 1, true), entry(0xA, 3), entry(0xF, 10)};

    // F4: canonical differs only on the protected quest stack and on gold. Native keeps the local quest stack, removes
    // the ordinary 0xA and gold, and adds gold 4. That is convergence.
    Inventory canonical;
    canonical.Entries = {entry(0xA, 2, true), entry(0xF, 4)};
    REQUIRE(Inventory::CanReproduceSnapshot(canonical, before));
    Inventory after;
    after.Entries = {entry(0xA, 1, true), entry(0xF, 4)};
    REQUIRE_FALSE(after.MatchesSnapshot(canonical)); // the v5 receipt check never converged
    REQUIRE(after.MatchesReplaceableSnapshot(canonical, before));
    REQUIRE_FALSE(before.MatchesReplaceableSnapshot(canonical, before)); // a replacement is needed

    Inventory wrongGold = after;
    wrongGold.Entries[1].Count = 5;
    REQUIRE_FALSE(wrongGold.MatchesReplaceableSnapshot(canonical, before));

    // F4b: canonical holds ordinary stacks of the protected base. Native application would drop them (lost items), so
    // the correction is not reproducible and its native result never counts as convergence (fail closed).
    Inventory withOrdinary;
    withOrdinary.Entries = {entry(0xA, 2, true), entry(0xA, 5), entry(0xF, 4)};
    REQUIRE_FALSE(Inventory::CanReproduceSnapshot(withOrdinary, before));
    REQUIRE_FALSE(after.MatchesReplaceableSnapshot(withOrdinary, before));
    // Nothing to do when this client already holds exactly those ordinary stacks.
    Inventory alreadyThere;
    alreadyThere.Entries = {entry(0xA, 1, true), entry(0xA, 5), entry(0xF, 4)};
    REQUIRE(alreadyThere.MatchesReplaceableSnapshot(withOrdinary, alreadyThere));

    // F4a: a canonical quest flag on a base this client does not protect cannot be recreated natively; the unflagged
    // stack it produces converges.
    Inventory plainBefore;
    plainBefore.Entries = {entry(0xF, 10)};
    Inventory flaggedCanonical;
    flaggedCanonical.Entries = {entry(0xA, 2, true), entry(0xF, 4)};
    REQUIRE(Inventory::CanReproduceSnapshot(flaggedCanonical, plainBefore));
    Inventory plainAfter;
    plainAfter.Entries = {entry(0xF, 4)};
    REQUIRE_FALSE(plainAfter.MatchesReplaceableSnapshot(flaggedCanonical, plainBefore)); // missing the 0xA stack
    plainAfter.Entries.push_back(entry(0xA, 2));                                          // reachable: no quest flag
    REQUIRE_FALSE(plainAfter.MatchesSnapshot(flaggedCanonical));
    REQUIRE(plainAfter.MatchesReplaceableSnapshot(flaggedCanonical, plainBefore));
    plainAfter.Entries.back().Count = 3;
    REQUIRE_FALSE(plainAfter.MatchesReplaceableSnapshot(flaggedCanonical, plainBefore));
}

namespace
{
// Server side of RequestInventoryChanges for one player: Player::RegisterOperation's high-water mark, then the delta.
struct HighWaterServer
{
    uint64_t LastOperation{};
    int64_t Applied{};
    std::vector<uint64_t> Accepted;
    std::vector<uint64_t> RejectedStale;

    void Receive(uint64_t aOperationId, int32_t aCount)
    {
        if (aOperationId <= LastOperation)
        {
            RejectedStale.push_back(aOperationId);
            return;
        }
        LastOperation = aOperationId;
        Accepted.push_back(aOperationId);
        Applied += aCount;
    }
};

struct FakeRequest
{
    uint64_t OperationId;
    int32_t Count;
};

struct FakeBinding
{
    uint32_t Id;
    uint64_t CreatedAt;
};

using Outbox = InventoryCausalOrder::OrderedOutbox<FakeRequest, FakeBinding>;
} // namespace

TEST_CASE("A refused inventory request is delivered in order before any later request", "[encoding.inventory]")
{
    HighWaterServer server;
    bool admit = true;
    const auto send = [&](const FakeRequest& acRequest)
    {
        if (!admit)
            return false;
        server.Receive(acRequest.OperationId, acRequest.Count);
        return true;
    };

    Outbox outbox;
    CHECK(outbox.Submit({1, +3}, {1, 0}, send) == Outbox::Submission::Sent);
    admit = false;
    CHECK(outbox.Submit({2, -1}, {1, 0}, send) == Outbox::Submission::Queued);
    admit = true;
    // The transport would admit this one, but it must not overtake operation 2: the server's high-water mark would
    // then reject 2 forever and the item would be lost (v5 made the binding sticky instead).
    CHECK(outbox.Submit({3, +5}, {2, 0}, send) == Outbox::Submission::Queued);
    CHECK(server.Accepted == std::vector<uint64_t>{1});

    std::vector<uint64_t> admitted;
    const auto valid = [](const FakeBinding&) { return true; };
    const auto onAdmitted = [&](const Outbox::Entry& acEntry) { admitted.push_back(acEntry.Request.OperationId); };
    const auto onDiscarded = [](const Outbox::Entry&) { FAIL("nothing is stale here"); };
    CHECK(outbox.Flush(valid, send, onAdmitted, onDiscarded) == 2);
    CHECK(outbox.Empty());
    CHECK(admitted == std::vector<uint64_t>{2, 3});
    CHECK(server.Accepted == std::vector<uint64_t>{1, 2, 3});
    CHECK(server.RejectedStale.empty());
    CHECK(server.Applied == 3 - 1 + 5); // every delta applied exactly once

    // Flushing again sends nothing twice.
    CHECK(outbox.Flush(valid, send, onAdmitted, onDiscarded) == 0);
    CHECK(server.Accepted.size() == 3);
}

TEST_CASE("The outbox stops at the first refusal and discards only replaced bindings", "[encoding.inventory]")
{
    HighWaterServer server;
    int refusalsLeft = 0;
    const auto send = [&](const FakeRequest& acRequest)
    {
        if (refusalsLeft > 0)
        {
            --refusalsLeft;
            return false;
        }
        server.Receive(acRequest.OperationId, acRequest.Count);
        return true;
    };

    Outbox outbox;
    refusalsLeft = 1;
    REQUIRE(outbox.Submit({10, 1}, {7, 100}, send) == Outbox::Submission::Queued);
    REQUIRE(outbox.Submit({11, 1}, {8, 100}, send) == Outbox::Submission::Queued);
    REQUIRE(outbox.Submit({12, 1}, {7, 100}, send) == Outbox::Submission::Queued);

    // Binding 8 was recreated (new CreatedAt): its request is stale and dropped, the others still go in order.
    const auto valid = [](const FakeBinding& acBinding) { return acBinding.Id != 8; };
    std::vector<uint64_t> admitted;
    std::vector<uint64_t> discarded;
    refusalsLeft = 2;
    CHECK(outbox.Flush(valid, send, [&](const Outbox::Entry& e) { admitted.push_back(e.Request.OperationId); },
                       [&](const Outbox::Entry& e) { discarded.push_back(e.Request.OperationId); }) == 0);
    CHECK(outbox.Size() == 3); // the first refusal stops the flush before anything is dropped
    refusalsLeft = 0;
    CHECK(outbox.Flush(valid, send, [&](const Outbox::Entry& e) { admitted.push_back(e.Request.OperationId); },
                       [&](const Outbox::Entry& e) { discarded.push_back(e.Request.OperationId); }) == 2);
    CHECK(admitted == std::vector<uint64_t>{10, 12});
    CHECK(discarded == std::vector<uint64_t>{11});
    CHECK(server.Accepted == std::vector<uint64_t>{10, 12});
}

TEST_CASE("A full outbox reports the loss and a session end retires every queued request", "[encoding.inventory]")
{
    Outbox outbox;
    const auto refuse = [](const FakeRequest&) { return false; };
    for (uint64_t i = 1; i <= Outbox::kCapacity; ++i)
        REQUIRE(outbox.Submit({i, 1}, {1, 0}, refuse) == Outbox::Submission::Queued);
    CHECK(outbox.Submit({Outbox::kCapacity + 1, 1}, {1, 0}, refuse) == Outbox::Submission::Overflow);
    CHECK(outbox.Size() == Outbox::kCapacity);

    size_t retired = 0;
    outbox.Clear([&](const Outbox::Entry&) { ++retired; });
    CHECK(retired == Outbox::kCapacity);
    CHECK(outbox.Empty());
}

TEST_CASE("Queued or lost requests keep server state from replacing the inventory", "[encoding.inventory]")
{
    InventoryBindingState binding;
    binding.LastSentOperation = binding.CreatedAt + 1;
    CHECK(binding.CanApply(binding.LastSentOperation));

    binding.QueuedOperations = 1; // a newer request waits behind a refusal: the server has not seen it
    CHECK(binding.HasUnsentOperations());
    CHECK_FALSE(binding.CanApply(binding.LastSentOperation));
    binding.QueuedOperations = 0;
    CHECK(binding.CanApply(binding.LastSentOperation));

    binding.SendFailed = true; // lost for good: only a new binding re-baselines
    CHECK_FALSE(binding.CanApply(binding.LastSentOperation));
    CHECK(binding.HasUnsentOperations());
}
