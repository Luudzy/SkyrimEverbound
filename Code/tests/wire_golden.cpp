// EVB-REV-CI-01 N1 / AUD-TST-02 & EVB-REV-NET0304 N1:
// Cross-platform golden byte-vector wire contract tests (Windows MSVC x64 <-> Linux amd64/arm64)
// and deterministic pre-authentication decode gate verification.
#include <EncodingPch.h>

#include <PreAuthGate.h>
#include <Protocol.h>
#include <Messages/AuthenticationRequest.h>
#include <Messages/AuthenticationResponse.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/DrawWeaponRequest.h>
#include <Messages/NotifyDeathStateChange.h>
#include <Messages/NotifyPlayerHealthUpdate.h>
#include <Messages/RequestOwnershipTransfer.h>
#include <Messages/ServerMessageFactory.h>

#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <catch2/catch.hpp>

#include <cstdint>
#include <vector>

namespace
{
std::vector<uint8_t> SerializeClient(const ClientMessage& acMessage)
{
    TiltedPhoques::Buffer buffer(4096);
    TiltedPhoques::Buffer::Writer writer(&buffer);
    acMessage.Serialize(writer);
    REQUIRE(writer.Size() <= buffer.GetSize());
    const auto* pData = buffer.GetWriteData();
    return std::vector<uint8_t>(pData, pData + writer.Size());
}

std::vector<uint8_t> SerializeServer(const ServerMessage& acMessage)
{
    TiltedPhoques::Buffer buffer(4096);
    TiltedPhoques::Buffer::Writer writer(&buffer);
    acMessage.Serialize(writer);
    REQUIRE(writer.Size() <= buffer.GetSize());
    const auto* pData = buffer.GetWriteData();
    return std::vector<uint8_t>(pData, pData + writer.Size());
}

template <typename TMessage>
TMessage ExtractClient(const std::vector<uint8_t>& acBytes)
{
    TiltedPhoques::ViewBuffer view(const_cast<uint8_t*>(acBytes.data()), acBytes.size());
    TiltedPhoques::Buffer::Reader reader(&view);
    const ClientMessageFactory factory;
    auto pMessage = factory.Extract(reader);
    REQUIRE(pMessage != nullptr);
    REQUIRE(pMessage->GetOpcode() == TMessage::Opcode);
    return *static_cast<const TMessage*>(pMessage.get());
}

template <typename TMessage>
TMessage ExtractServer(const std::vector<uint8_t>& acBytes)
{
    TiltedPhoques::ViewBuffer view(const_cast<uint8_t*>(acBytes.data()), acBytes.size());
    TiltedPhoques::Buffer::Reader reader(&view);
    const ServerMessageFactory factory;
    auto pMessage = factory.Extract(reader);
    REQUIRE(pMessage != nullptr);
    REQUIRE(pMessage->GetOpcode() == TMessage::Opcode);
    return *static_cast<const TMessage*>(pMessage.get());
}
} // namespace

TEST_CASE("Protocol::IsPreAuthPacketAllowed rejects empty and non-auth packets before decode (AUD-NET-03 / EVB-REV-NET0304 N1)", "[wire.golden][preauth]")
{
    // Null pointer and empty buffer must be rejected.
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(nullptr, 0));
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(nullptr, 8));
    const uint8_t cDummy = 0;
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(&cDummy, 0));

    // Real serialized AuthenticationRequest must be admitted.
    AuthenticationRequest auth{};
    auth.Version = "everbound-test";
    auth.Username = "Dragonborn";
    const auto cAuthBytes = SerializeClient(auth);
    CHECK(Protocol::IsPreAuthPacketAllowed(cAuthBytes.data(), cAuthBytes.size()));

    // Non-auth client opcodes must be rejected before ClientMessageFactory::Extract().
    DrawWeaponRequest draw{};
    draw.Id = 0x1234u;
    draw.IsWeaponDrawn = true;
    draw.OwnershipEpoch = 7u;
    const auto cDrawBytes = SerializeClient(draw);
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(cDrawBytes.data(), cDrawBytes.size()));

    // Forged raw packet carrying a non-auth opcode followed by max-count bytes is rejected in O(1).
    const std::vector<uint8_t> cForgedNonAuth{
        static_cast<uint8_t>(kRequestActionEvents), 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(cForgedNonAuth.data(), cForgedNonAuth.size()));

    // Out-of-range opcodes must also be rejected.
    const std::vector<uint8_t> cOutOfRange{static_cast<uint8_t>(kClientOpcodeMax), 0x00, 0x00};
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(cOutOfRange.data(), cOutOfRange.size()));
    const std::vector<uint8_t> cInvalidMax{0xFFu, 0x00, 0x00};
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(cInvalidMax.data(), cInvalidMax.size()));
}

TEST_CASE("Golden wire byte vectors stay bit-identical across compilers and architectures (AUD-TST-02 / EVB-REV-CI-01 N1)", "[wire.golden]")
{
    // 1. DrawWeaponRequest (protocol v3 with OwnershipEpoch)
    {
        DrawWeaponRequest msg{};
        msg.Id = 0x11223344u;
        msg.IsWeaponDrawn = true;
        msg.OwnershipEpoch = 9u;
        msg.HasOwnershipEpoch = true;

        const std::vector<uint8_t> cGolden{0x1F, 0xC4, 0xE6, 0x88, 0x89, 0x01, 0x13, 0x00};
        CHECK(SerializeClient(msg) == cGolden);
        CHECK(ExtractClient<DrawWeaponRequest>(cGolden) == msg);
    }

    // 2. NotifyDeathStateChange (server-authoritative death + ownership epoch)
    {
        NotifyDeathStateChange msg{};
        msg.Id = 0x00010203u;
        msg.OwnershipEpoch = 42u;
        msg.IsDead = true;

        const std::vector<uint8_t> cGolden{0x13, 0x83, 0x84, 0x04, 0x2A, 0x01};
        CHECK(SerializeServer(msg) == cGolden);
        CHECK(ExtractServer<NotifyDeathStateChange>(cGolden) == msg);
    }

    // 3. NotifyPlayerHealthUpdate (HUD health float IEEE-754 little-endian wire format)
    {
        NotifyPlayerHealthUpdate msg{};
        msg.PlayerId = 7u;
        msg.Percentage = 75.0f;

        const std::vector<uint8_t> cGolden{0x30, 0x07, 0x00, 0x00, 0x96, 0x42};
        CHECK(SerializeServer(msg) == cGolden);
        CHECK(ExtractServer<NotifyPlayerHealthUpdate>(cGolden) == msg);
    }

    // 4. RequestOwnershipTransfer (DeclineGrant)
    {
        RequestOwnershipTransfer msg{};
        msg.ServerId = 0x55AAu;
        msg.OwnershipEpoch = 5u;
        msg.Reason = OwnershipReleaseReason::DeclineGrant;
        msg.WorldSpaceId = GameId(0u, 0x3Cu);
        msg.CellId = GameId(0u, 0x9644u);
        msg.Position.x = 12.5f;
        msg.Position.y = -24.25f;
        msg.Position.z = 3.0f;

        const std::vector<uint8_t> cGolden{
            0x15, 0xAA, 0xAB, 0x01, 0x05, 0x01, 0x3C, 0x00, 0xC4, 0xAC,
            0x02, 0x00, 0x62, 0x00, 0x00, 0x0C, 0x00, 0x18, 0x00, 0x00};
        CHECK(SerializeClient(msg) == cGolden);
        CHECK(ExtractClient<RequestOwnershipTransfer>(cGolden) == msg);
    }

    // 5. AuthenticationRequest (frozen v5 + 0x1F capability wire vector)
    {
        AuthenticationRequest msg{};
        msg.DiscordId = 0x0102030405060708ull;
        msg.SKSEActive = true;
        msg.MO2Active = false;
        msg.Token = "tok";
        msg.Version = "evb-golden";
        msg.Username = "Hero";
        msg.WorldSpaceId = GameId(0u, 0x3Cu);
        msg.CellId = GameId(0u, 0x9644u);
        msg.Level = 15u;
        msg.PlayerTime.TimeScale = 20.0f;
        msg.PlayerTime.Time = 12.5f;
        msg.PlayerTime.Year = 201u;
        msg.PlayerTime.Month = 7u;
        msg.PlayerTime.Day = 17u;
        msg.ProtocolVersion = 5u;
        msg.Capabilities = 0x1Full;

        const std::vector<uint8_t> cGolden{
            0x00, 0x88, 0x8E, 0x98, 0xA8, 0xC0, 0xE0, 0x80, 0x81, 0x01, 0x0D, 0x00, 0x74, 0x6F,
            0x6B, 0x0A, 0x65, 0x76, 0x62, 0x2D, 0x67, 0x6F, 0x6C, 0x64, 0x65, 0x6E, 0x00, 0x80,
            0x00, 0x48, 0x65, 0x72, 0x6F, 0x3C, 0x00, 0xC4, 0xAC, 0x02, 0x00, 0x0F, 0x00, 0x00,
            0xA0, 0x41, 0x00, 0x00, 0x48, 0x41, 0x11, 0x07, 0xC9, 0x01, 0x05, 0x1F};
        CHECK(SerializeClient(msg) == cGolden);
        CHECK(ExtractClient<AuthenticationRequest>(cGolden) == msg);
    }
}

TEST_CASE("Inventory transfer wire preserves endpoint versions and exact terminal result", "[wire.golden][inventory.transfer]")
{
    RequestInventoryTransfer request;
    request.Transfer = {7, 9, {0x1234, 2}, {0x100005, 0}};
    request.Stack.BaseId = GameId(0, 0x63);
    request.Quantity = 3;
    const std::vector<uint8_t> cRequest{
        0x36, 0x07, 0x09, 0xB4, 0x24, 0x02, 0x85, 0x80, 0x40, 0x00, 0x03,
        0x63, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    CHECK(SerializeClient(request) == cRequest);
    const auto cDecodedRequest = ExtractClient<RequestInventoryTransfer>(cRequest);
    CHECK(cDecodedRequest.Transfer == request.Transfer);
    CHECK(cDecodedRequest.Quantity == 3);
    CHECK(cDecodedRequest.Stack == request.Stack);

    auto enchanted = request;
    enchanted.Stack.ExtraEnchantId = GameId(7, 0x421);
    enchanted.Stack.ExtraEnchantCharge = 345;
    enchanted.Stack.ExtraHealth = 1.25f;
    enchanted.Stack.ExtraSoulLevel = -1;
    enchanted.Stack.EnchantData.Effects.push_back({1.75f, 2, 3, 4.25f, GameId(2, 0x321)});
    const auto cDecodedEnchanted = ExtractClient<RequestInventoryTransfer>(SerializeClient(enchanted));
    CHECK(cDecodedEnchanted.Stack == enchanted.Stack);
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(cRequest.data(), cRequest.size()));

    const auto rejectsRequest = [](std::vector<uint8_t> aBytes)
    {
        TiltedPhoques::ViewBuffer view(aBytes.data(), aBytes.size());
        TiltedPhoques::Buffer::Reader reader(&view);
        return !ClientMessageFactory{}.Extract(reader);
    };
    auto nonCanonical = cRequest;
    nonCanonical.push_back(0);
    CHECK(rejectsRequest(nonCanonical));
    nonCanonical = cRequest;
    nonCanonical[11] |= 0x80;
    nonCanonical.insert(nonCanonical.begin() + 12, {0x80, 0x80, 0x80, 0x10});
    CHECK(rejectsRequest(nonCanonical));
    nonCanonical = cRequest;
    nonCanonical[13] = 0x80;
    nonCanonical.insert(nonCanonical.begin() + 14, {0x80, 0x80, 0x80, 0x10});
    CHECK(rejectsRequest(nonCanonical));

    NotifyInventoryTransferResult result;
    result.Transfer = request.Transfer;
    result.Result = InventoryTransfer::Result::Applied;
    result.AppliedQuantity = 2;
    result.Source = InventoryTransfer::StackState{1, 0};
    result.Destination = InventoryTransfer::StackState{3, 2};
    const std::vector<uint8_t> cResult{
        0x3A, 0x07, 0x09, 0xB4, 0x24, 0x02, 0x85, 0x80, 0x40, 0x00,
        0x01, 0x02, 0x07, 0x00, 0x0C, 0x08, 0x00};
    CHECK(SerializeServer(result) == cResult);
    const auto cDecodedResult = ExtractServer<NotifyInventoryTransferResult>(cResult);
    CHECK(cDecodedResult.Transfer == request.Transfer);
    CHECK(cDecodedResult.Result == InventoryTransfer::Result::Applied);
    CHECK(cDecodedResult.AppliedQuantity == 2);
    CHECK(cDecodedResult.Source == result.Source);
    CHECK(cDecodedResult.Destination == result.Destination);

    result.Result = InventoryTransfer::Result::RecoveryRequired;
    result.AppliedQuantity = 0;
    result.Source.reset();
    result.Destination.reset();
    const auto cRecovery = ExtractServer<NotifyInventoryTransferResult>(SerializeServer(result));
    CHECK(cRecovery.Result == InventoryTransfer::Result::RecoveryRequired);
    CHECK_FALSE(cRecovery.Source.has_value());
    CHECK_FALSE(cRecovery.Destination.has_value());
}

TEST_CASE("Inventory transfer factories reject incomplete or inconsistent payloads", "[wire.golden][inventory.transfer]")
{
    const auto extractClient = [](std::vector<uint8_t>& aBytes)
    {
        TiltedPhoques::ViewBuffer view(aBytes.data(), aBytes.size());
        TiltedPhoques::Buffer::Reader reader(&view);
        return ClientMessageFactory{}.Extract(reader);
    };
    const auto extractServer = [](std::vector<uint8_t>& aBytes)
    {
        TiltedPhoques::ViewBuffer view(aBytes.data(), aBytes.size());
        TiltedPhoques::Buffer::Reader reader(&view);
        return ServerMessageFactory{}.Extract(reader);
    };

    RequestInventoryTransfer request;
    request.Transfer = {7, 9, {0, 0}, {5, 2}};
    request.Stack.BaseId = GameId(0, 0x63);
    request.Quantity = 1;
    auto bytes = SerializeClient(request);
    REQUIRE(extractClient(bytes));
    for (size_t i = bytes.size() - 1; i > 0; --i)
    {
        bytes.resize(i);
        CHECK_FALSE(extractClient(bytes));
    }

    request.Quantity = 0x80000000;
    bytes = SerializeClient(request);
    CHECK_FALSE(extractClient(bytes));
    request.Quantity = 1;
    request.Stack.Count = 1;
    bytes = SerializeClient(request);
    CHECK_FALSE(extractClient(bytes));
    request.Stack.Count = 0;
    request.Stack.EnchantData.Effects.resize(InventoryTransfer::kMaxStackEffects);
    bytes = SerializeClient(request);
    REQUIRE(extractClient(bytes));
    request.Stack.EnchantData.Effects.emplace_back();
    bytes = SerializeClient(request);
    CHECK_FALSE(extractClient(bytes));

    NotifyInventoryTransferResult result;
    result.Transfer = request.Transfer;
    result.Result = InventoryTransfer::Result::Applied;
    result.AppliedQuantity = 1;
    result.Source = InventoryTransfer::StackState{1, 0};
    result.Destination = InventoryTransfer::StackState{1, 1};
    bytes = SerializeServer(result);
    REQUIRE(extractServer(bytes));
    for (size_t i = bytes.size() - 1; i > 0; --i)
    {
        bytes.resize(i);
        CHECK_FALSE(extractServer(bytes));
    }

    result.Destination->Count = 0;
    bytes = SerializeServer(result);
    CHECK_FALSE(extractServer(bytes));
    result.Destination->Count = 1;
    result.Source->Revision = 0;
    bytes = SerializeServer(result);
    CHECK_FALSE(extractServer(bytes));
    result.Source.reset();
    bytes = SerializeServer(result);
    CHECK_FALSE(extractServer(bytes));
    result.Result = InventoryTransfer::Result::Rejected;
    bytes = SerializeServer(result);
    CHECK_FALSE(extractServer(bytes));
    result.AppliedQuantity = 0;
    bytes = SerializeServer(result);
    CHECK(extractServer(bytes));
    bytes.push_back(0);
    CHECK_FALSE(extractServer(bytes));
    result.Result = InventoryTransfer::Result::RecoveryRequired;
    bytes = SerializeServer(result);
    CHECK_FALSE(extractServer(bytes));
}


TEST_CASE("Inventory observation carries only the endpoint in view", "[wire.golden][inventory.transfer]")
{
    NotifyInventoryTransferObservation observation;
    observation.Stack.BaseId = GameId(0, 0x63);
    observation.Destination = NotifyInventoryTransferObservation::EndpointState{{0x100005, 2}, {9, 1}};
    const auto cEncoded = SerializeServer(observation);
    const auto cReceived = ExtractServer<NotifyInventoryTransferObservation>(cEncoded);
    CHECK(cEncoded.front() == 0x3B);
    CHECK(cReceived.Stack == observation.Stack);
    CHECK_FALSE(cReceived.Source.has_value());
    REQUIRE(cReceived.Destination);
    CHECK(cReceived.Destination->Binding == observation.Destination->Binding);
    CHECK(cReceived.Destination->Stack == observation.Destination->Stack);

    observation.Source = observation.Destination;
    auto bytes = SerializeServer(observation);
    TiltedPhoques::ViewBuffer view(bytes.data(), bytes.size());
    TiltedPhoques::Buffer::Reader reader(&view);
    CHECK_FALSE(ServerMessageFactory{}.Extract(reader));
}

TEST_CASE("Cross-session transfer recovery and AuthenticationResponse session token enforce canonical wire", "[wire.golden][inventory.transfer]")
{
    AuthenticationResponse auth;
    auth.Type = AuthenticationResponse::ResponseType::kAccepted;
    auth.Version = "evb-v7";
    auth.PlayerId = 4;
    auth.ProtocolVersion = kProtocolVersion;
    auth.Capabilities = kProtocolCapabilities;
    auth.Settings.ProtagonistMode = true;
    auth.TransferSession = {0x9988776655443322ull, 0x1122334455667788ull, 0xAABBCCDDEEFF0011ull};
    const auto cAuthBytes = SerializeServer(auth);
    const auto cDecodedAuth = ExtractServer<AuthenticationResponse>(cAuthBytes);
    CHECK(cDecodedAuth.ProtocolVersion == 7);
    CHECK(cDecodedAuth.Capabilities == kProtocolCapabilities);
    CHECK(cDecodedAuth.TransferSession == auth.TransferSession);

    // Without kCapInventoryTransfer, TransferSession stays zeroed.
    AuthenticationResponse authV6 = auth;
    authV6.ProtocolVersion = 6;
    authV6.Capabilities = kProtocolCapabilities & ~kCapInventoryTransfer;
    authV6.TransferSession = {};
    const auto cDecodedV6 = ExtractServer<AuthenticationResponse>(SerializeServer(authV6));
    CHECK(cDecodedV6.TransferSession == InventoryTransfer::SessionToken{});

    // RequestInventoryTransferRecovery strict round-trip & rejection of mismatched SessionId.
    RequestInventoryTransferRecovery recovery;
    recovery.OriginalSession = auth.TransferSession;
    recovery.OriginalRequest.Transfer = {auth.TransferSession.SessionId, 11, {0x1234, 0}, {0x5678, 1}};
    recovery.OriginalRequest.Stack.BaseId = GameId(0, 0x63B44);
    recovery.OriginalRequest.Quantity = 1;
    const auto cRecBytes = SerializeClient(recovery);
    CHECK(cRecBytes.front() == static_cast<uint8_t>(kRequestInventoryTransferRecovery));
    CHECK_FALSE(Protocol::IsPreAuthPacketAllowed(cRecBytes.data(), cRecBytes.size()));
    const auto cDecodedRec = ExtractClient<RequestInventoryTransferRecovery>(cRecBytes);
    CHECK(cDecodedRec.OriginalSession == recovery.OriginalSession);
    CHECK(cDecodedRec.OriginalRequest.Transfer == recovery.OriginalRequest.Transfer);
    CHECK(cDecodedRec.OriginalRequest.Quantity == 1);

    // Mismatched SessionId between OriginalSession and OriginalRequest must fail decode.
    auto badRec = recovery;
    badRec.OriginalRequest.Transfer.SessionId ^= 1ull;
    auto badBytes = SerializeClient(badRec);
    {
        TiltedPhoques::ViewBuffer view(badBytes.data(), badBytes.size());
        TiltedPhoques::Buffer::Reader reader(&view);
        CHECK_FALSE(ClientMessageFactory{}.Extract(reader));
    }

    // ObjectData::IsContainer distinguishes containers from doors on the wire.
    AssignObjectsRequest assign;
    ObjectData door{};
    door.Id = GameId(0, 0x1001);
    door.IsContainer = false;
    ObjectData chest{};
    chest.Id = GameId(0, 0x1002);
    chest.IsContainer = true;
    assign.Objects.push_back(door);
    assign.Objects.push_back(chest);
    const auto cDecodedAssign = ExtractClient<AssignObjectsRequest>(SerializeClient(assign));
    REQUIRE(cDecodedAssign.Objects.size() == 2);
    CHECK_FALSE(cDecodedAssign.Objects[0].IsContainer);
    CHECK(cDecodedAssign.Objects[1].IsContainer);
}
