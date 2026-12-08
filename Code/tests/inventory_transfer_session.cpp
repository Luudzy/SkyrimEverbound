#include <EncodingPch.h>
#include <server/Game/InventoryTransferSession.h>
#include <catch2/catch.hpp>
#include <limits>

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
