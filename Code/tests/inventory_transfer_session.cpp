#include <EncodingPch.h>
#include <Protocol.h>
#include <InventoryCausalOrder.h>
#include <InventoryTransferReconcile.h>
#include <server/Game/InventoryTransferSession.h>
#include <catch2/catch.hpp>
#include <limits>
#include <vector>

TEST_CASE("Inventory transfer retries and receipts stay bound to the stored result", "[inventory.transfer]")
{
    InventoryTransferSession session;
    RequestInventoryTransfer request;
    request.Transfer = {7, 9, {3, 0}, {4, 2}};
    request.Stack.BaseId = GameId(0, 0x63);
    request.Quantity = 3;
    auto retry = request;

    NotifyInventoryTransferResult result;
    result.Transfer = request.Transfer;
    result.Result = InventoryTransfer::Result::Applied;
    result.AppliedQuantity = 2;
    result.Source = InventoryTransfer::StackState{1, 0};
    result.Destination = InventoryTransfer::StackState{3, 2};

    CHECK_FALSE(session.IsAwaitingApplication());
    CHECK_FALSE(session.MarkApplied(result.Transfer));
    session.Store(std::move(request), result);
    REQUIRE(session.IsAwaitingApplication());
    REQUIRE(session.Find(retry));
    CHECK(session.Find(retry)->AppliedQuantity == 2);

    --retry.Quantity;
    CHECK_FALSE(session.Find(retry));
    ++retry.Quantity;
    retry.Stack.ExtraHealth = 1.25f;
    CHECK_FALSE(session.Find(retry));
    retry.Stack.ExtraHealth = 0.0f;
    ++retry.Transfer.Destination.OwnershipEpoch;
    CHECK_FALSE(session.Find(retry));
    CHECK_FALSE(session.MarkApplied(retry.Transfer));
    --retry.Transfer.Destination.OwnershipEpoch;
    ++retry.Transfer.SessionId;
    CHECK_FALSE(session.Find(retry));
    CHECK_FALSE(session.MarkApplied(retry.Transfer));
    CHECK(session.IsAwaitingApplication());

    CHECK(session.MarkApplied(result.Transfer));
    CHECK(session.MarkApplied(result.Transfer));
    CHECK_FALSE(session.IsAwaitingApplication());
    --retry.Transfer.SessionId;
    REQUIRE(session.Find(retry));

    ++retry.Transfer.OperationId;
    auto later = result;
    later.Transfer = retry.Transfer;
    later.Result = InventoryTransfer::Result::Rejected;
    later.AppliedQuantity = 0;
    session.Store(std::move(retry), later);
    CHECK_FALSE(session.MarkApplied(result.Transfer));
    CHECK(session.IsAwaitingApplication());
    CHECK(session.MarkApplied(later.Transfer));
}


TEST_CASE("A rejected non-finite stack can recover its terminal receipt", "[inventory.transfer]")
{
    InventoryTransferSession session;
    RequestInventoryTransfer request;
    request.Transfer = {7, 9, {3, 0}, {4, 2}};
    request.Stack.BaseId = GameId(0, 0x63);
    request.Stack.ExtraCharge = std::numeric_limits<float>::quiet_NaN();
    request.Quantity = 1;
    auto retry = request;

    NotifyInventoryTransferResult result;
    result.Transfer = request.Transfer;
    session.Store(std::move(request), result);
    REQUIRE(session.Find(retry));
    CHECK(session.Find(retry)->Result == InventoryTransfer::Result::Rejected);
    retry.Stack.ExtraCharge = 0.0f;
    CHECK_FALSE(session.Find(retry));
}


TEST_CASE("Inventory observation refusal retains bounded ordered publication", "[inventory.transfer]")
{
    InventoryTransferSession session;
    using Clock = InventoryTransferSession::Clock;
    const Clock::time_point cNow{};
    for (uint32_t i = 0; i < InventoryTransferSession::kObservationCapacity; ++i)
    {
        REQUIRE(session.HasObservationCapacity());
        NotifyInventoryTransferObservation message;
        message.Stack.BaseId = GameId(0, 0x63 + i);
        message.Source = NotifyInventoryTransferObservation::EndpointState{{7, 0}, {}};
        session.QueueObservation(std::move(message), cNow);
    }
    CHECK_FALSE(session.HasObservationCapacity());

    size_t attempts = 0;
    REQUIRE(session.PublishObservation(cNow, [&](const auto& acMessage)
    {
        ++attempts;
        CHECK(acMessage.Stack.BaseId == GameId(0, 0x63));
        return false;
    }));
    CHECK_FALSE(session.HasObservationCapacity());

    REQUIRE(session.PublishObservation(cNow, [&](const auto& acMessage)
    {
        ++attempts;
        CHECK(acMessage.Stack.BaseId == GameId(0, 0x63));
        return true;
    }));
    CHECK(session.HasObservationCapacity());
    CHECK(attempts == 2);

    CHECK_FALSE(session.PublishObservation(cNow + InventoryTransferSession::kObservationRetention, [&](const auto&)
    {
        ++attempts;
        return true;
    }));
    CHECK(attempts == 2);
}

TEST_CASE("Protocol capability negotiation strips kCapInventoryTransfer when prerequisites are missing", "[inventory.transfer][protocol]")
{
    CHECK(Protocol::NegotiateCapabilities(kProtocolCapabilities, kProtocolCapabilities) == kProtocolCapabilities);
    CHECK((Protocol::NegotiateCapabilities(kProtocolCapabilities, kProtocolCapabilities) & kCapInventoryTransfer) != 0);

    // Missing any prerequisite bit strips 0x40.
    const uint64_t cMissingSnapshot = kProtocolCapabilities & ~kCapInventorySnapshotRecovery;
    CHECK((Protocol::NegotiateCapabilities(cMissingSnapshot, kProtocolCapabilities) & kCapInventoryTransfer) == 0);
    const uint64_t cMissingCausal = kProtocolCapabilities & ~kCapCausalInventoryCorrection;
    CHECK((Protocol::NegotiateCapabilities(cMissingCausal, kProtocolCapabilities) & kCapInventoryTransfer) == 0);
    const uint64_t cMissingRevision = kProtocolCapabilities & ~kCapInventoryCorrectionRevision;
    CHECK((Protocol::NegotiateCapabilities(cMissingRevision, kProtocolCapabilities) & kCapInventoryTransfer) == 0);

    // Legacy peer (0) stays 0.
    CHECK(Protocol::NegotiateCapabilities(0, kProtocolCapabilities) == 0);
}

TEST_CASE("InventoryTransferArchive replays immutable outcomes only with matching secret and intent", "[inventory.transfer]")
{
    InventoryTransferArchive archive;
    using Clock = InventoryTransferArchive::Clock;
    const Clock::time_point cNow{};

    const InventoryTransfer::SessionToken cToken{0xCAFE1234ull, 0x1111222233334444ull, 0x5555666677778888ull};
    RequestInventoryTransfer request;
    request.Transfer = {cToken.SessionId, 42, {10, 0}, {20, 1}};
    request.Stack.BaseId = GameId(0, 0x63B44);
    request.Quantity = 1;

    NotifyInventoryTransferResult response;
    response.Transfer = request.Transfer;
    response.Result = InventoryTransfer::Result::Applied;
    response.AppliedQuantity = 1;
    response.Source = InventoryTransfer::StackState{2, 0};
    response.Destination = InventoryTransfer::StackState{1, 1};

    archive.Archive(cToken, request, response, cNow);
    REQUIRE(archive.Size() == 1);
    CHECK(archive.ContainsSessionId(cToken.SessionId));

    // Exact match returns immutable response idempotently.
    const auto* pFound1 = archive.Find(cToken, request, cNow + std::chrono::seconds(10));
    REQUIRE(pFound1 != nullptr);
    CHECK(pFound1->Result == InventoryTransfer::Result::Applied);
    CHECK(pFound1->AppliedQuantity == 1);

    const auto* pFound2 = archive.Find(cToken, request, cNow + std::chrono::seconds(20));
    REQUIRE(pFound2 != nullptr);
    CHECK(pFound2->AppliedQuantity == 1);

    // Wrong secret is rejected.
    auto wrongSecret = cToken;
    wrongSecret.SecretLow ^= 1ull;
    CHECK(archive.Find(wrongSecret, request, cNow) == nullptr);

    // Altered intent is rejected.
    auto alteredReq = request;
    alteredReq.Quantity = 2;
    CHECK(archive.Find(cToken, alteredReq, cNow) == nullptr);

    // Expiration prunes the archived outcome.
    CHECK(archive.Find(cToken, request, cNow + InventoryTransferArchive::kRetention) == nullptr);
    CHECK(archive.Size() == 0);

    // Capacity bound evicts oldest sessions.
    for (uint64_t i = 1; i <= InventoryTransferArchive::kCapacity + 5; ++i)
    {
        InventoryTransfer::SessionToken tok{i, i * 17, i * 31};
        RequestInventoryTransfer req = request;
        req.Transfer.SessionId = i;
        NotifyInventoryTransferResult res = response;
        res.Transfer.SessionId = i;
        archive.Archive(tok, req, res, cNow);
    }
    CHECK(archive.Size() == InventoryTransferArchive::kCapacity);
    CHECK_FALSE(archive.ContainsSessionId(1));
    CHECK(archive.ContainsSessionId(InventoryTransferArchive::kCapacity + 5));
}

TEST_CASE("ADR-0017 client delta compensation and shared reconciliation conserve stacks across concurrent races", "[inventory.transfer][reconcile]")
{
    using namespace InventoryTransferReconcile;

    // S1a / S5: simultaneous withdraw of last Ruby/Pelt (captured 1, applied 0 -> loser reverses -1 on player, chest stays 0).
    CHECK(ComputePlayerCompensationDelta(1, 0, true) == -1);
    CHECK(ComputeSharedReconciliationDelta(0, 0, 0) == 0);

    // Winner of S1a: captured 1, applied 1 -> 0 compensation on player, chest matches 0.
    CHECK(ComputePlayerCompensationDelta(1, 1, true) == 0);
    CHECK(ComputeSharedReconciliationDelta(0, 0, 0) == 0);

    // S2: chest starts 2, P1 & P2 both optimistically withdraw 1 -> P2 local chest=1, server says count=0 -> delta -1!
    CHECK(ComputePlayerCompensationDelta(1, 1, true) == 0);
    CHECK(ComputeSharedReconciliationDelta(1, 0, 0) == -1);

    // S3: opposite directions (chest 2; P1 withdraws 1, P2 deposits 1 -> P2 local chest=3, server says count=2 -> delta -1).
    CHECK(ComputePlayerCompensationDelta(1, 1, false) == 0);
    CHECK(ComputeSharedReconciliationDelta(3, 2, 0) == -1);

    // Denied deposit restores +deficit to local player without overwriting later player mutations.
    CHECK(ComputePlayerCompensationDelta(3, 1, false) == 2);
    CHECK(ComputePlayerCompensationDelta(3, 0, false) == 3);

    // S4: denied withdraw followed by queued local deposit (+1 pending) preserves queued deposit on chest.
    CHECK(ComputeSharedReconciliationDelta(1, 0, +1) == 0);
    // And if chest locally had 0 while server has 2 and another withdraw (-1) is still queued:
    CHECK(ComputeSharedReconciliationDelta(0, 2, -1) == +1);

    // ADR17-F1: cross-session non-zero player compensation must sync to the new server session.
    CHECK(ShouldSyncPlayerCompensationToNewSession(true, -1));
    CHECK(ShouldSyncPlayerCompensationToNewSession(true, +2));
    CHECK_FALSE(ShouldSyncPlayerCompensationToNewSession(true, 0));
    CHECK_FALSE(ShouldSyncPlayerCompensationToNewSession(false, -1));

    // ADR17-F4: mixed-extra batch nested adds stay distinct buckets while homogeneous stacks coalesce.
    std::vector<Inventory::Entry> buckets;
    Inventory::Entry plain{};
    plain.BaseId = GameId(0, 0x12EB7);
    plain.Count = 1;
    Inventory::Entry enchanted = plain;
    enchanted.ExtraEnchantId = GameId(0, 0x4605A);
    enchanted.ExtraEnchantCharge = 250;
    Inventory::Entry plain2 = plain;
    plain2.Count = 2;

    RecordNestedTransferBucket(buckets, plain);
    RecordNestedTransferBucket(buckets, enchanted);
    RecordNestedTransferBucket(buckets, plain2);
    REQUIRE(buckets.size() == 2);
    CHECK(buckets[0].Count == 3);
    CHECK(buckets[0].ExtraEnchantId == GameId{});
    CHECK(buckets[1].Count == 1);
    CHECK(buckets[1].ExtraEnchantId == GameId(0, 0x4605A));
}

TEST_CASE("Astra I3 OrderedOutbox unblocks permanently unrepresentable head while preserving transient refusal order", "[inventory.outbox][astra.i3]")
{
    using Outbox = InventoryCausalOrder::OrderedOutbox<uint64_t, uint32_t>;
    Outbox outbox;

    REQUIRE(outbox.Enqueue(1, 100) == Outbox::Submission::Queued);
    REQUIRE(outbox.Enqueue(2, 200) == Outbox::Submission::Queued);
    REQUIRE(outbox.Enqueue(3, 200) == Outbox::Submission::Queued);

    std::vector<uint64_t> admitted;
    std::vector<uint64_t> unrepresentable;

    // 1. Transient refusal at head (op 1) keeps strict FIFO order — op 2 and op 3 MUST NOT overtake it.
    const size_t cSentTransient = outbox.FlushWithDisposition(
        [](uint32_t) { return true; },
        [](uint64_t) { return Outbox::SendDisposition::RetryLater; },
        [&](const Outbox::Entry& acEntry) { admitted.push_back(acEntry.Request); },
        [](const Outbox::Entry&) {},
        [&](const Outbox::Entry& acEntry) { unrepresentable.push_back(acEntry.Request); });
    CHECK(cSentTransient == 0);
    CHECK(admitted.empty());
    CHECK(unrepresentable.empty());
    CHECK(outbox.Size() == 3);

    // 2. Permanent unrepresentable head (op 1 on target 100) is evicted for recovery and unblocks op 2 and op 3 on target 200.
    const size_t cSentAfter = outbox.FlushWithDisposition(
        [](uint32_t) { return true; },
        [](uint64_t aOp)
        {
            return aOp == 1 ? Outbox::SendDisposition::Unrepresentable : Outbox::SendDisposition::Admitted;
        },
        [&](const Outbox::Entry& acEntry) { admitted.push_back(acEntry.Request); },
        [](const Outbox::Entry&) {},
        [&](const Outbox::Entry& acEntry) { unrepresentable.push_back(acEntry.Request); });
    CHECK(cSentAfter == 2);
    CHECK(unrepresentable == std::vector<uint64_t>{1});
    CHECK(admitted == std::vector<uint64_t>{2, 3});
    CHECK(outbox.Empty());
}
