#include <EncodingPch.h>
#include <InventoryCausalOrder.h>
#include <Structs/Inventory.h>
#include <catch2/catch.hpp>

#include "../client/Components/InventoryBindingState.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <random>
#include <tuple>
#include <vector>

namespace
{
Inventory::Entry MakeItem(uint32_t aBaseId, int32_t aCount)
{
    Inventory::Entry entry{};
    entry.BaseId = GameId(0, aBaseId);
    entry.Count = aCount;
    return entry;
}

int64_t SumItemBase(const Inventory& acInv, uint32_t aBaseId)
{
    int64_t total = 0;
    for (const auto& entry : acInv.Entries)
    {
        if (entry.BaseId == GameId(0, aBaseId) && entry.Count > 0)
            total += entry.Count;
    }
    return total;
}

// Independent conservation oracle (never delegates arithmetic to Inventory::AddOrRemoveEntry).
struct IndependentOracle
{
    struct Key
    {
        uint32_t ContainerId;
        uint32_t BaseId;
        bool operator<(const Key& acRhs) const noexcept
        {
            return ContainerId != acRhs.ContainerId ? ContainerId < acRhs.ContainerId : BaseId < acRhs.BaseId;
        }
    };

    std::map<Key, int64_t> Stock;
    int64_t NetCreated{};
    int64_t NetConsumed{};

    void Seed(uint32_t aContainer, uint32_t aBase, int64_t aCount)
    {
        Stock[{aContainer, aBase}] = aCount;
    }

    int32_t ApplyDelta(uint32_t aContainer, uint32_t aBase, int32_t aDelta)
    {
        int64_t& cur = Stock[{aContainer, aBase}];
        if (aDelta == 0)
            return 0;
        if (aDelta < 0)
        {
            const int64_t req = -static_cast<int64_t>(aDelta);
            const int64_t removed = std::min(cur, req);
            cur -= removed;
            NetConsumed += removed;
            return -static_cast<int32_t>(removed);
        }
        const int64_t maxAdd = static_cast<int64_t>(std::numeric_limits<int32_t>::max()) - cur;
        const int64_t added = std::min<int64_t>(aDelta, maxAdd);
        cur += added;
        NetCreated += added;
        return static_cast<int32_t>(added);
    }

    int64_t TotalWorldStock() const
    {
        int64_t total = 0;
        for (const auto& [k, v] : Stock)
            total += v;
        return total;
    }
};

struct WireInvReq
{
    uint32_t ContainerId{};
    uint32_t Epoch{};
    uint64_t OperationId{};
    Inventory::Entry Item{};
};

struct WireBinding
{
    uint32_t ContainerId{};
    uint32_t Epoch{};
    uint64_t CreatedAt{};
};
} // namespace

TEST_CASE("QA independent conservation oracle holds under seeded multi-container refusals and clamping", "[qa.inventory][conservation]")
{
    using namespace InventoryCausalOrder;
    constexpr std::array<uint32_t, 3> kSeeds = {101u, 2026u, 99991u};
    constexpr std::array<uint32_t, 3> kContainers = {10u, 20u, 30u};
    constexpr std::array<uint32_t, 3> kItems = {0xFu, 0x1397Eu, 0x3AD74u}; // Gold, IronSword, WolfPelt

    for (const uint32_t cSeed : kSeeds)
    {
        INFO("seed=" << cSeed);
        std::mt19937 rng(cSeed);
        std::uniform_int_distribution<size_t> pickContainer(0, kContainers.size() - 1);
        std::uniform_int_distribution<size_t> pickItem(0, kItems.size() - 1);
        // Biased slightly negative so clamping & PendingCorrections actually trigger on every seed.
        std::uniform_int_distribution<int32_t> pickDelta(-35, 20);
        std::uniform_int_distribution<int> pct(0, 99);

        IndependentOracle oracle;
        std::map<uint32_t, Inventory> serverInvs;
        std::map<uint32_t, uint32_t> serverEpochs;
        std::map<uint32_t, uint64_t> serverRevisions;
        std::map<uint32_t, InventoryBindingState> clientBindings;

        int64_t initialTotal = 0;
        for (uint32_t cid : kContainers)
        {
            serverEpochs[cid] = 1;
            serverRevisions[cid] = 1;
            clientBindings[cid] = InventoryBindingState{};
            for (uint32_t item : kItems)
            {
                const int32_t startCount = 30;
                oracle.Seed(cid, item, startCount);
                serverInvs[cid].Entries.push_back(MakeItem(item, startCount));
                initialTotal += startCount;
            }
        }

        // Production ordered outbox and recovery queue, with a model of the server high-water mark.
        OrderedOutbox<WireInvReq, WireBinding> outbox;
        PendingCorrections corrections;
        std::deque<WireInvReq> intended;
        uint64_t serverHighWater = 0;
        uint64_t rejectedStaleHwm = 0;
        uint64_t clampedCount = 0;
        auto now = PendingCorrections::Clock::time_point{};

        const auto dropCb = [](const PendingCorrections::Entry&, PendingCorrections::DropReason) {};

        auto deliverToServer = [&](const WireInvReq& acReq)
        {
            if (acReq.OperationId <= serverHighWater)
            {
                ++rejectedStaleHwm;
                return;
            }
            if (serverEpochs[acReq.ContainerId] != acReq.Epoch)
                return;
            REQUIRE_FALSE(intended.empty());
            const auto& next = intended.front();
            REQUIRE(acReq.OperationId == next.OperationId);
            REQUIRE(acReq.ContainerId == next.ContainerId);
            REQUIRE(acReq.Epoch == next.Epoch);
            REQUIRE(acReq.Item == next.Item);
            intended.pop_front();

            serverHighWater = acReq.OperationId;

            Inventory::Entry applied = acReq.Item;
            applied.Count = std::max(applied.Count, -std::numeric_limits<int32_t>::max());
            const int32_t cRequested = acReq.Item.Count;
            const int32_t cProdApplied = serverInvs[acReq.ContainerId].AddOrRemoveEntry(applied);
            const int32_t cOracleApplied = oracle.ApplyDelta(acReq.ContainerId, acReq.Item.BaseId.BaseId, applied.Count);
            REQUIRE(cProdApplied == cOracleApplied);
            if (cProdApplied != 0)
                ++serverRevisions[acReq.ContainerId];

            const bool cClamped = cProdApplied != cRequested;
            if (cClamped)
                ++clampedCount;
            REQUIRE(corrections.Track({acReq.ContainerId, acReq.Epoch}, acReq.OperationId, cClamped, now, dropCb));
        };

        size_t transportRefusals = 0;
        for (int step = 0; step < 240; ++step)
        {
            now += std::chrono::milliseconds(50);
            const uint32_t cid = kContainers[pickContainer(rng)];
            const uint32_t base = kItems[pickItem(rng)];
            int32_t delta = pickDelta(rng);
            if (delta == 0)
                delta = -7;

            auto& binding = clientBindings[cid];
            const uint64_t opId = InventoryMutation::NextStamp();
            REQUIRE(AdmitLocalChange(opId, binding.CreatedAt) == ChangeAdmission::Send);

            // Simulate 35% transient transport refusal rate.
            auto sendFn = [&](const WireInvReq& acReq)
            {
                if (pct(rng) < 35)
                {
                    ++transportRefusals;
                    return false;
                }
                deliverToServer(acReq);
                return true;
            };

            // Flush before submit, mirroring InventoryService::OnInventoryChangeEvent.
            outbox.Flush(
                [&](const WireBinding& acB) { return clientBindings[acB.ContainerId].CreatedAt == acB.CreatedAt && serverEpochs[acB.ContainerId] == acB.Epoch; },
                sendFn,
                [&](const auto& acEntry)
                {
                    auto& b = clientBindings[acEntry.Binding.ContainerId];
                    b.LastSentOperation = std::max(b.LastSentOperation, acEntry.Request.OperationId);
                    if (b.QueuedOperations != 0)
                        --b.QueuedOperations;
                },
                [](const auto&) {});

            WireInvReq req{cid, serverEpochs[cid], opId, MakeItem(base, delta)};
            WireBinding wb{cid, serverEpochs[cid], binding.CreatedAt};
            intended.push_back(req);
            const auto sub = outbox.Submit(req, wb, sendFn);
            REQUIRE(sub != OrderedOutbox<WireInvReq, WireBinding>::Submission::Overflow);
            if (sub == OrderedOutbox<WireInvReq, WireBinding>::Submission::Sent)
                binding.LastSentOperation = opId;
            else
                ++binding.QueuedOperations;
        }

        // Drain all remaining queued operations once transport recovers.
        auto reliableSend = [&](const WireInvReq& acReq)
        {
            deliverToServer(acReq);
            return true;
        };
        outbox.Flush(
            [&](const WireBinding& acB) { return clientBindings[acB.ContainerId].CreatedAt == acB.CreatedAt; },
            reliableSend,
            [&](const auto& acEntry)
            {
                auto& b = clientBindings[acEntry.Binding.ContainerId];
                b.LastSentOperation = std::max(b.LastSentOperation, acEntry.Request.OperationId);
                if (b.QueuedOperations != 0)
                    --b.QueuedOperations;
            },
            [](const auto&) {});

        REQUIRE(outbox.Empty());
        REQUIRE(intended.empty());
        REQUIRE(transportRefusals > 0);
        REQUIRE(clampedCount > 0);
        // Zero legitimate operations may be lost to HWM rejection when OrderedOutbox gates refusals.
        REQUIRE(rejectedStaleHwm == 0);

        // Drain pending corrections and confirm receipts AFTER Update() returns (matching async wire delivery,
        // since PendingCorrections::Update erases and re-pushes the entry around its noexcept aSend callback).
        size_t correctionsConfirmed = 0;
        for (int tick = 0; tick < 64; ++tick)
        {
            now += PendingCorrections::kSendInterval;
            std::vector<std::tuple<Target, uint64_t, uint64_t>> toConfirm;
            corrections.Update(
                now,
                [&](Target aTarget) { return PendingCorrections::Resolution<Inventory>::Ready(serverInvs[aTarget.ServerId]); },
                [&](const PendingCorrections::Entry& acEntry, const Inventory&)
                {
                    const uint64_t cRevision = serverRevisions[acEntry.Binding.ServerId];
                    auto& binding = clientBindings[acEntry.Binding.ServerId];
                    if (binding.CanApply(acEntry.OperationId))
                    {
                        binding.LastAppliedCorrection = acEntry.OperationId;
                        binding.LastAppliedCorrectionRevision = cRevision;
                        toConfirm.emplace_back(acEntry.Binding, acEntry.OperationId, cRevision);
                    }
                    return cRevision;
                },
                dropCb);
            for (const auto& [target, op, revision] : toConfirm)
            {
                corrections.Confirm(target, op, revision);
                ++correctionsConfirmed;
            }
        }
        REQUIRE(correctionsConfirmed > 0);

        // Post-drain proof: after another kRetryInterval, zero pending corrections remain to resend.
        now += PendingCorrections::kRetryInterval;
        size_t unexpectedResends = 0;
        corrections.Update(
            now,
            [&](Target aTarget) { return PendingCorrections::Resolution<Inventory>::Ready(serverInvs[aTarget.ServerId]); },
            [&](const PendingCorrections::Entry&, const Inventory&)
            {
                ++unexpectedResends;
                return true;
            },
            dropCb);
        REQUIRE(unexpectedResends == 0);

        // Compare production Inventory with the independent oracle by container, base item and total.
        int64_t serverTotal = 0;
        for (uint32_t cid : kContainers)
        {
            REQUIRE(clientBindings[cid].QueuedOperations == 0);
            for (const auto& entry : serverInvs[cid].Entries)
                REQUIRE(entry.Count > 0);
            for (uint32_t item : kItems)
            {
                const int64_t prodCount = SumItemBase(serverInvs[cid], item);
                const int64_t oracleCount = oracle.Stock[{cid, item}];
                REQUIRE(prodCount >= 0);
                REQUIRE(prodCount == oracleCount);
                serverTotal += prodCount;
            }
        }
        REQUIRE(serverTotal == initialTotal + oracle.NetCreated - oracle.NetConsumed);
        REQUIRE(serverTotal == oracle.TotalWorldStock());
    }
}

TEST_CASE("QA negative control: overtaking a refused inventory request breaks HWM conservation", "[qa.inventory][negative-control]")
{
    // Demonstrates that without OrderedOutbox, admitting op 2 while op 1 was refused causes server HWM
    // to silently drop op 1 on retry, losing items relative to the independent conservation oracle.
    IndependentOracle expectedOracle;
    expectedOracle.Seed(10, 0xF, 100);
    expectedOracle.ApplyDelta(10, 0xF, +20); // op 1 intended
    expectedOracle.ApplyDelta(10, 0xF, +5);  // op 2 intended

    Inventory brokenServer;
    brokenServer.Entries.push_back(MakeItem(0xF, 100));
    uint64_t hwm = 0;
    auto receive = [&](uint64_t opId, int32_t delta) -> bool
    {
        if (opId <= hwm)
            return false;
        hwm = opId;
        brokenServer.AddOrRemoveEntry(MakeItem(0xF, delta));
        return true;
    };

    // op 1 refused by transport, op 2 overtakes it, then op 1 is retried -> rejected by HWM!
    REQUIRE(receive(2, +5));
    REQUIRE_FALSE(receive(1, +20));
    CHECK(SumItemBase(brokenServer, 0xF) == 105);
    CHECK(SumItemBase(brokenServer, 0xF) != expectedOracle.Stock[{10, 0xF}]); // 20 gold permanently lost
}
