// EVB-NET-01 N2: systematic truncation sweeps over real messages. Every proper prefix of a serialized message must be
// rejected by the factory (never dispatched with zeroed fields). The only prefixes that may decode are the ones that drop
// an OPTIONAL trailing section by design, and those must still carry every required field unchanged.
#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <catch2/catch.hpp>
#include <type_traits>

#include <Messages/ActivateRequest.h>
#include <Messages/AssignCharacterRequest.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/DrawWeaponRequest.h>
#include <Messages/InventoryCorrectionApplied.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/RequestActionEvents.h>
#include <Messages/ServerMessageFactory.h>

using namespace TiltedPhoques;

namespace
{
template <typename TFactory, typename TMessage, typename TEquivalent>
size_t SweepTruncations(const TMessage& aMessage, TEquivalent&& aRequiredFieldsEqual)
{
    Buffer full(8192);
    Buffer::Writer writer(&full);
    aMessage.Serialize(writer);
    const size_t total = (writer.GetBitPosition() + 7) / 8;
    REQUIRE(total > 2);

    const TFactory factory;
    size_t accepted = 0;

    {
        ViewBuffer whole(const_cast<uint8_t*>(full.GetData()), total);
        Buffer::Reader reader(&whole);
        auto decoded = factory.Extract(reader);
        REQUIRE(decoded);
        REQUIRE(decoded->GetOpcode() == aMessage.GetOpcode());
        CHECK(aRequiredFieldsEqual(*static_cast<const TMessage*>(decoded.get())));
    }

    for (size_t cut = 0; cut < total; ++cut)
    {
        ViewBuffer view(const_cast<uint8_t*>(full.GetData()), cut);
        Buffer::Reader reader(&view);
        auto decoded = factory.Extract(reader);
        if (!decoded)
            continue;

        ++accepted;
        INFO("cut " << cut << " of " << total << " bytes was accepted");
        REQUIRE(decoded->GetOpcode() == aMessage.GetOpcode());
        // Accepted only if it is the legitimate optional-trailing-section case: required fields are intact.
        CHECK(aRequiredFieldsEqual(*static_cast<const TMessage*>(decoded.get())));
    }
    return accepted;
}
} // namespace

TEST_CASE("every truncation of a message without optional fields is rejected (client messages)", "[protocol.strict]")
{
    ActivateRequest request;
    request.Id = GameId(0x100, 0x2000);
    request.CellId = GameId(0x100, 0x3000);
    request.ActivatorId = 0x1234;
    request.PreActivationOpenState = 3;

    const size_t accepted = SweepTruncations<ClientMessageFactory>(request, [&](const ActivateRequest& d) { return d.Id == request.Id && d.CellId == request.CellId && d.ActivatorId == request.ActivatorId && d.PreActivationOpenState == request.PreActivationOpenState; });
    CHECK(accepted == 0);
}

TEST_CASE("every truncation of a server message is rejected", "[protocol.strict]")
{
    NotifyEquipmentChanges notify;
    notify.ServerId = 0x300046;
    notify.OwnershipEpoch = 2;
    notify.ItemId = GameId{0, 0x214E0};
    notify.EquipSlotId = GameId{0, 0x13F42};
    notify.Count = 1;

    const size_t accepted = SweepTruncations<ServerMessageFactory>(notify, [&](const NotifyEquipmentChanges& d) { return d.ServerId == notify.ServerId && d.OwnershipEpoch == notify.OwnershipEpoch && d.ItemId == notify.ItemId && d.EquipSlotId == notify.EquipSlotId && d.Count == notify.Count; });
    CHECK(accepted == 0);
}

TEST_CASE("truncations of messages with an optional epoch only ever drop the optional section", "[protocol.strict]")
{
    SECTION("DrawWeaponRequest")
    {
        DrawWeaponRequest request;
        request.Id = 0x300046;
        request.IsWeaponDrawn = true;
        request.OwnershipEpoch = 9;
        const size_t accepted = SweepTruncations<ClientMessageFactory>(request, [&](const DrawWeaponRequest& d) { return d.Id == request.Id && d.IsWeaponDrawn == request.IsWeaponDrawn; });
        CHECK(accepted <= 1); // only the cut that removes the whole epoch field
    }

    SECTION("RequestActionEvents")
    {
        RequestActionEvents request;
        request.Actions[5] = {};
        request.Actions[9] = {};
        request.OwnershipEpochs[5] = 3;
        request.OwnershipEpochs[9] = 7;
        const size_t accepted = SweepTruncations<ClientMessageFactory>(request, [&](const RequestActionEvents& d) { return d.Actions.count(5) == 1 && d.Actions.count(9) == 1; });
        CHECK(accepted <= 1); // only the cut that removes the whole epoch section
    }

    SECTION("AssignCharacterRequest")
    {
        AssignCharacterRequest request;
        request.Cookie = 7;
        request.ReferenceId = GameId{0xFFFFFFFFu, 0xEF0};
        request.FormId = GameId{0, 0xA27CC};
        request.QuestId = GameId{0, 0x2610C};
        request.QuestAliasId = 25;
        const size_t accepted = SweepTruncations<ClientMessageFactory>(request, [&](const AssignCharacterRequest& d) { return d.Cookie == request.Cookie && d.ReferenceId == request.ReferenceId && d.FormId == request.FormId; });
        CHECK(accepted <= 1);
    }
}

TEST_CASE("an empty or one-byte packet is never accepted", "[protocol.strict]")
{
    const ClientMessageFactory client;
    const ServerMessageFactory server;
    for (size_t size : {0u, 1u})
    {
        uint8_t byte = 0;
        ViewBuffer view(&byte, size);
        {
            Buffer::Reader reader(&view);
            CHECK_FALSE(client.Extract(reader));
        }
        {
            Buffer::Reader reader(&view);
            CHECK_FALSE(server.Extract(reader));
        }
    }
}

namespace
{
template <typename TFactory, typename TMessage> bool RoundTripsStrictly(const char* apName, size_t& aFailures)
{
    TMessage message;
    if constexpr (std::is_same_v<TMessage, InventoryCorrectionApplied>)
        message.OperationId = 1;
    if constexpr (std::is_same_v<TMessage, NotifyCausalInventoryCorrection>)
    {
        message.AckOperationId = 1;
        message.Revision = 1;
    }
    if constexpr (std::is_same_v<TMessage, RequestInventoryTransfer> ||
                  std::is_same_v<TMessage, NotifyInventoryTransferResult> ||
                  std::is_same_v<TMessage, InventoryTransferApplied>)
        message.Transfer = {1, 1, {1, 0}, {2, 1}};
    if constexpr (std::is_same_v<TMessage, RequestInventoryTransfer>)
    {
        message.Quantity = 1;
        message.Stack.BaseId = GameId(0, 0x63);
    }
    if constexpr (std::is_same_v<TMessage, NotifyInventoryTransferObservation>)
    {
        message.Stack.BaseId = GameId(0, 0x63);
        message.Source = NotifyInventoryTransferObservation::EndpointState{{1, 0}, {2, 0}};
    }
    if constexpr (std::is_same_v<TMessage, RequestInventoryTransferRecovery>)
    {
        message.OriginalSession = {1, 2, 3};
        message.OriginalRequest.Transfer = {1, 1, {1, 0}, {2, 1}};
        message.OriginalRequest.Quantity = 1;
        message.OriginalRequest.Stack.BaseId = GameId(0, 0x63);
    }
    Buffer buffer(16384);
    Buffer::Writer writer(&buffer);
    message.Serialize(writer);
    const size_t bytes = (writer.GetBitPosition() + 7) / 8;

    ViewBuffer view(const_cast<uint8_t*>(buffer.GetData()), bytes);
    Buffer::Reader reader(&view);
    const TFactory factory;
    auto decoded = factory.Extract(reader);
    const bool ok = decoded && decoded->GetOpcode() == message.GetOpcode();
    if (!ok)
    {
        ++aFailures;
        WARN("strict decoder rejected its own serialization of " << apName);
    }
    return ok;
}
} // namespace

TEST_CASE("every client message round-trips through the strict decoder", "[protocol.strict]")
{
    size_t failures = 0;
    size_t checked = 0;
    ClientMessageFactory::Visit(
        [&](auto& aEntry)
        {
            using T = typename std::remove_reference_t<decltype(aEntry)>::Type;
            ++checked;
            RoundTripsStrictly<ClientMessageFactory, T>(typeid(T).name(), failures);
            return false;
        });
    INFO("checked " << checked << " client message types");
    CHECK(checked > 20);
    CHECK(failures == 0);
}

TEST_CASE("every server message round-trips through the strict decoder", "[protocol.strict]")
{
    size_t failures = 0;
    size_t checked = 0;
    ServerMessageFactory::Visit(
        [&](auto& aEntry)
        {
            using T = typename std::remove_reference_t<decltype(aEntry)>::Type;
            ++checked;
            RoundTripsStrictly<ServerMessageFactory, T>(typeid(T).name(), failures);
            return false;
        });
    INFO("checked " << checked << " server message types");
    CHECK(checked > 20);
    CHECK(failures == 0);
}
