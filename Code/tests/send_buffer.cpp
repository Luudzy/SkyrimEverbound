#include <EncodingPch.h>
#include <ModDiagnostics.h>
#include <SendBuffer.h>
#include <ReadCount.h>
#include <Messages/AuthenticationRequest.h>
#include <Messages/AuthenticationResponse.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/ServerMessageFactory.h>
#include <Messages/NotifyFactionsChanges.h>
#include <Messages/RequestFactionsChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <TiltedCore/ScratchAllocator.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <catch2/catch.hpp>
#include <cstring>
#include <vector>

namespace
{
struct ClientPayloadMessage final : ClientMessage
{
    explicit ClientPayloadMessage(size_t aSize)
        : ClientMessage(kAuthenticationRequest)
        , Data(aSize, 0x5A)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override
    {
        aWriter.WriteBytes(Data.data(), Data.size());
        aWriter.WriteBits(0xAB, 8); // A small write after a failed large write must not hide overflow.
    }

    std::vector<uint8_t> Data;
};

struct ServerPayloadMessage final : ServerMessage
{
    explicit ServerPayloadMessage(size_t aSize)
        : ServerMessage(kAuthenticationResponse)
        , Data(aSize, 0x3C)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override
    {
        aWriter.WriteBytes(Data.data(), Data.size());
        aWriter.WriteBits(0xCD, 8);
    }

    std::vector<uint8_t> Data;
};
} // namespace

TEST_CASE("Client send buffer rejects partial messages and accepts exact fits", "[encoding.send]")
{
    auto& allocator = *TiltedPhoques::Allocator::GetDefault();
    constexpr size_t kCapacity = 512 * 1024;
    const ClientPayloadMessage empty(0);
    const SendBuffer::PacketBuffer overhead(empty, allocator, 64);
    REQUIRE(overhead.IsComplete());

    const ClientPayloadMessage exact(kCapacity - overhead.Size());
    const SendBuffer::PacketBuffer full(exact, allocator, kCapacity);
    REQUIRE(full.IsComplete());
    REQUIRE(full.Size() == kCapacity);
    REQUIRE(full.GetData()[kCapacity - 1] == 0xAB);

    const ClientPayloadMessage oversized(kCapacity);
    const SendBuffer::PacketBuffer rejected(oversized, allocator, kCapacity);
    REQUIRE_FALSE(rejected.IsComplete());
    REQUIRE(rejected.Size() < kCapacity);
}

TEST_CASE("Server fixed scratch buffer rejects overflow and stays reusable for subsequent valid messages", "[encoding.send]")
{
    constexpr size_t kCapacity = 4096;
    SendBuffer::FixedScratchBuffer scratch(kCapacity);

    const ServerPayloadMessage empty(0);
    size_t overheadSize = 0;
    REQUIRE(scratch.Serialize(empty, overheadSize));
    REQUIRE(overheadSize > 0);

    const ServerPayloadMessage exact(kCapacity - overheadSize);
    size_t exactSize = 0;
    REQUIRE(scratch.Serialize(exact, exactSize));
    REQUIRE(exactSize == kCapacity);
    REQUIRE(scratch.GetData()[kCapacity - 1] == 0xCD);

    const ServerPayloadMessage oversized(kCapacity);
    size_t rejectedSize = 999;
    REQUIRE_FALSE(scratch.Serialize(oversized, rejectedSize));
    REQUIRE(rejectedSize == 0);

    // Must recover cleanly on the next valid message without retaining failure state.
    const ServerPayloadMessage small(64);
    size_t smallSize = 0;
    REQUIRE(scratch.Serialize(small, smallSize));
    REQUIRE(smallSize == overheadSize + 64);
    REQUIRE(scratch.GetData()[smallSize - 1] == 0xCD);

    // Dirty the backing storage with 0xFF, trigger an overflow, then serialize and decode a bit-packed
    // AuthenticationResponse with Mods to verify no stale bits or sticky failure state leak across reuse.
    std::memset(scratch.GetData(), 0xFF, kCapacity);
    REQUIRE_FALSE(scratch.Serialize(oversized, rejectedSize));
    REQUIRE(rejectedSize == 0);

    AuthenticationResponse authResp;
    authResp.Type = AuthenticationResponse::ResponseType::kModsMismatch;
    authResp.PlayerId = 77;
    authResp.Version = "v-reuse";
    authResp.UserMods.ModList.push_back({"Skyrim.esm", 0, false});
    authResp.UserMods.ModList.push_back({"ccFish.esl", 1, true});

    size_t authSize = 0;
    REQUIRE(scratch.Serialize(authResp, authSize));
    REQUIRE(authSize > 1);

    TiltedPhoques::ViewBuffer authView(scratch.GetData() + 1, authSize - 1);
    TiltedPhoques::Buffer::Reader authReader(&authView);
    ServerMessageFactory factory;
    auto decoded = factory.Extract(authReader);
    REQUIRE(decoded != nullptr);
    REQUIRE(decoded->GetOpcode() == kAuthenticationResponse);
    const auto* pDecoded = static_cast<const AuthenticationResponse*>(decoded.get());
    REQUIRE(pDecoded->Type == AuthenticationResponse::ResponseType::kModsMismatch);
    REQUIRE(pDecoded->PlayerId == 77);
    REQUIRE(pDecoded->Version == "v-reuse");
    REQUIRE(pDecoded->UserMods == authResp.UserMods);
}

TEST_CASE("Large authentication retries after the scratch buffer overflows", "[encoding.send]")
{
    AuthenticationRequest request;
    for (uint16_t i = 0; i < 2000; ++i)
        request.UserMods.ModList.push_back({TiltedPhoques::String(40, 'x') + ".esp", i, true});

    TiltedPhoques::ScratchAllocator scratch(1 << 18);
    const SendBuffer::PacketBuffer small(request, scratch, 1 << 16);
    REQUIRE_FALSE(small.IsComplete());

    const SendBuffer::PacketBuffer large(request, *TiltedPhoques::Allocator::GetDefault(), 512 * 1024);
    REQUIRE(large.IsComplete());

    TiltedPhoques::ViewBuffer view(large.GetData() + 1, large.Size() - 1);
    TiltedPhoques::Buffer::Reader reader(&view);
    ClientMessageFactory factory;
    auto decoded = factory.Extract(reader);
    REQUIRE(decoded != nullptr);
    REQUIRE(decoded->GetOpcode() == kAuthenticationRequest);
    const auto* pAuth = static_cast<const AuthenticationRequest*>(decoded.get());
    REQUIRE(*pAuth == request);
}

TEST_CASE("Mods serialization bounds emitted entries to kMaxEntries without corrupting trailing fields", "[encoding.mods]")
{
    AuthenticationResponse response;
    response.Type = AuthenticationResponse::ResponseType::kModsMismatch;
    response.PlayerId = 42;
    response.Version = "v-test";
    for (size_t i = 0; i < Mods::kMaxEntries + 17; ++i)
    {
        Mods::Entry entry;
        entry.Filename = "m.esl";
        entry.Id = static_cast<uint16_t>((i % 4095) + 1);
        entry.IsLite = true;
        response.UserMods.ModList.push_back(std::move(entry));
    }

    const SendBuffer::PacketBuffer packed(response, *TiltedPhoques::Allocator::GetDefault(), 1 << 20);
    REQUIRE(packed.IsComplete());

    TiltedPhoques::ViewBuffer view(packed.GetData() + 1, packed.Size() - 1);
    TiltedPhoques::Buffer::Reader reader(&view);
    ServerMessageFactory factory;
    auto decoded = factory.Extract(reader);
    REQUIRE(decoded != nullptr);
    REQUIRE(decoded->GetOpcode() == kAuthenticationResponse);
    const auto* pDecoded = static_cast<const AuthenticationResponse*>(decoded.get());
    REQUIRE(pDecoded->Type == AuthenticationResponse::ResponseType::kModsMismatch);
    REQUIRE(pDecoded->UserMods.ModList.size() == Mods::kMaxEntries);
    REQUIRE(pDecoded->Version == "v-test");
    REQUIRE(pDecoded->PlayerId == 42);
}

TEST_CASE("Mods deserialization rejects mod counts above kMaxEntries and truncated payloads under DecodeStrict", "[encoding.mods]")
{
    // 1) Count > kMaxEntries (4097)
    {
        TiltedPhoques::Buffer buf(64);
        TiltedPhoques::Buffer::Writer writer(&buf);
        writer.WriteBits(Mods::kMaxEntries + 1, 13);

        TiltedPhoques::ViewBuffer view(buf.GetWriteData(), writer.Size());
        TiltedPhoques::Buffer::Reader reader(&view);
        Mods decoded;
        const bool cOk = DecodeStrict(reader, [&decoded](TiltedPhoques::Buffer::Reader& aR) {
            decoded.Deserialize(aR);
            return true;
        });
        REQUIRE_FALSE(cOk);
        REQUIRE(decoded.ModList.empty());
    }

    // 2) 1-byte truncated 13-bit count header
    {
        uint8_t oneByte[1]{0x01};
        TiltedPhoques::ViewBuffer view(oneByte, sizeof(oneByte));
        TiltedPhoques::Buffer::Reader reader(&view);
        Mods decoded;
        const bool cOk = DecodeStrict(reader, [&decoded](TiltedPhoques::Buffer::Reader& aR) {
            decoded.Deserialize(aR);
            return true;
        });
        REQUIRE_FALSE(cOk);
        REQUIRE(decoded.ModList.empty());
    }

    // 3) 2-byte forged payload claiming modCount == kMaxEntries (4096) with zero entry bytes
    {
        TiltedPhoques::Buffer buf(4);
        TiltedPhoques::Buffer::Writer writer(&buf);
        writer.WriteBits(Mods::kMaxEntries, 13);

        TiltedPhoques::ViewBuffer view(buf.GetWriteData(), writer.Size());
        TiltedPhoques::Buffer::Reader reader(&view);
        Mods decoded;
        const bool cOk = DecodeStrict(reader, [&decoded](TiltedPhoques::Buffer::Reader& aR) {
            decoded.Deserialize(aR);
            return true;
        });
        REQUIRE_FALSE(cOk);
        REQUIRE(decoded.ModList.empty());
    }

    // 4) Valid 2-entry payload truncated mid-list (cuts off second entry filename)
    {
        Mods full;
        full.ModList.push_back({"Skyrim.esm", 0, false});
        full.ModList.push_back({"Update.esm", 1, false});

        TiltedPhoques::Buffer buf(128);
        TiltedPhoques::Buffer::Writer writer(&buf);
        full.Serialize(writer);
        REQUIRE(writer.Size() > 8);

        TiltedPhoques::ViewBuffer view(buf.GetWriteData(), writer.Size() - 4);
        TiltedPhoques::Buffer::Reader reader(&view);
        Mods decoded;
        const bool cOk = DecodeStrict(reader, [&decoded](TiltedPhoques::Buffer::Reader& aR) {
            decoded.Deserialize(aR);
            return true;
        });
        REQUIRE_FALSE(cOk);
    }
}

TEST_CASE("Normalized plugin registry assigns identical server ModId regardless of ASCII casing", "[encoding.mods]")
{
    struct RegEntry
    {
        uint32_t id;
        uint32_t refCount;
    };
    TiltedPhoques::Map<TiltedPhoques::String, RegEntry> standardMap;
    TiltedPhoques::Map<TiltedPhoques::String, RegEntry> liteMap;
    uint32_t seed = 0;

    const auto cAdd = [&](auto& aMap, const char* apName) {
        return ModDiagnostics::RegisterNormalizedPlugin(aMap, seed, apName, [](const uint32_t aId) { return RegEntry{aId, 1}; });
    };

    const uint32_t cSkyrimUpper = cAdd(standardMap, "Skyrim.esm");
    const uint32_t cSkyrimLower = cAdd(standardMap, "skyrim.esm");
    const uint32_t cUpdateUpper = cAdd(standardMap, "UPDATE.ESM");
    const uint32_t cUpdateMixed = cAdd(standardMap, "Update.esm");
    const uint32_t cLiteMixed = cAdd(liteMap, "ccExtra.esl");
    const uint32_t cLiteUpper = cAdd(liteMap, "CCEXTRA.ESL");

    REQUIRE(cSkyrimUpper == 0);
    REQUIRE(cSkyrimLower == cSkyrimUpper);
    REQUIRE(cUpdateUpper == 1);
    REQUIRE(cUpdateMixed == cUpdateUpper);
    REQUIRE(cLiteMixed == 2);
    REQUIRE(cLiteUpper == cLiteMixed);
    REQUIRE(seed == 3);
    REQUIRE(standardMap.at("skyrim.esm").refCount == 2);
    REQUIRE(standardMap.at("update.esm").refCount == 2);
    REQUIRE(liteMap.at("ccextra.esl").refCount == 2);
}

TEST_CASE("ModPolicy diagnostics match case-insensitively and keep extra FE 000 plugins distinct from missing ones", "[encoding.mods]")
{
    TiltedPhoques::Vector<TiltedPhoques::String> serverMods;
    serverMods.push_back("Skyrim.esm");
    serverMods.push_back("Update.esm");
    serverMods.push_back("RequiredQuest.esp");

    TiltedPhoques::Vector<Mods::Entry> clientMods;
    clientMods.push_back({"skyrim.esm", 0, false});
    clientMods.push_back({"UPDATE.ESM", 1, false});
    // Extra lite plugin at FE 000 has Id == 0 on wire; must be rewritten to non-zero sentinel so UI labels it "remove".
    clientMods.push_back({"ccExtraFirstLite.esl", 0, true});
    clientMods.push_back({"CCEXTRAFIRSTLITE.ESL", 0, true}); // duplicate casing should dedup
    clientMods.push_back({"ExtraStandard.esp", 7, false});

    const auto cReport = ModDiagnostics::ComputeModPolicyMismatch(serverMods, clientMods);
    REQUIRE(cReport.HasMismatch());
    REQUIRE(cReport.TruncatedCount == 0);
    REQUIRE(cReport.MissingOnClient.size() == 1);
    REQUIRE(cReport.MissingOnClient[0].Filename == "RequiredQuest.esp");
    REQUIRE(cReport.MissingOnClient[0].Id == 0);

    REQUIRE(cReport.ExtraOnClient.size() == 2);
    REQUIRE(cReport.ExtraOnClient[0].Filename == "ccExtraFirstLite.esl");
    REQUIRE(cReport.ExtraOnClient[0].Id == 1);
    REQUIRE(cReport.ExtraOnClient[1].Filename == "ExtraStandard.esp");
    REQUIRE(cReport.ExtraOnClient[1].Id == 7);

    REQUIRE(cReport.WireEntries.size() == 3);
    REQUIRE(cReport.WireEntries[0].Filename == "RequiredQuest.esp");
    REQUIRE(cReport.WireEntries[0].Id == 0);
    REQUIRE(cReport.WireEntries[1].Filename == "ccExtraFirstLite.esl");
    REQUIRE(cReport.WireEntries[1].Id != 0);
    REQUIRE(cReport.WireEntries[2].Filename == "ExtraStandard.esp");
    REQUIRE(cReport.WireEntries[2].Id == 7);
}

TEST_CASE("ModPolicy wire report respects byte budget and peer diff / JSON escaping stay bounded and valid", "[encoding.mods]")
{
    TiltedPhoques::Vector<TiltedPhoques::String> serverMods;
    serverMods.push_back("Skyrim.esm");

    TiltedPhoques::Vector<Mods::Entry> clientMods;
    clientMods.push_back({"Skyrim.esm", 0, false});
    for (uint16_t i = 1; i <= 20; ++i)
    {
        Mods::Entry extra{};
        extra.Filename = "LongExtraPluginName_" + TiltedPhoques::String(std::to_string(i).c_str()) + ".esp";
        extra.Id = i;
        extra.IsLite = false;
        clientMods.push_back(std::move(extra));
    }

    const auto cCapped = ModDiagnostics::ComputeModPolicyMismatch(serverMods, clientMods, Mods::kMaxEntries, 128);
    REQUIRE(cCapped.HasMismatch());
    REQUIRE(cCapped.WireEntries.size() < 20);
    REQUIRE(cCapped.WireEntries.size() + cCapped.TruncatedCount == 20);

    TiltedPhoques::Vector<TiltedPhoques::String> baseline;
    baseline.push_back("Skyrim.esm");
    baseline.push_back("ccBGSSSE001-Fish.esm");
    TiltedPhoques::Vector<TiltedPhoques::String> joining;
    joining.push_back("skyrim.esm");
    joining.push_back("CustomFollower.esp");

    const auto cDiff = ModDiagnostics::ComputePeerModDiff(baseline, joining);
    REQUIRE(cDiff.HasMismatch());
    REQUIRE(cDiff.OnlyOnJoining.size() == 1);
    REQUIRE(cDiff.OnlyOnJoining[0] == "CustomFollower.esp");
    REQUIRE(cDiff.MissingOnJoining.size() == 1);
    REQUIRE(cDiff.MissingOnJoining[0] == "ccBGSSSE001-Fish.esm");

    const TiltedPhoques::String cPreview = ModDiagnostics::FormatModEntriesPreview(clientMods, 3);
    REQUIRE(cPreview == "Skyrim.esm, LongExtraPluginName_1.esp, LongExtraPluginName_2.esp, ... (+18 more)");

    const TiltedPhoques::String cEscaped = ModDiagnostics::EscapeJsonString("Bad\"Mod\\Name\n\r\t.esp");
    REQUIRE(cEscaped == "Bad\\\"Mod\\\\Name.esp");

    TiltedPhoques::Vector<TiltedPhoques::String> noisy;
    noisy.push_back("Evil\r\nFakeLogLine.esp");
    noisy.push_back("Normal.esp");
    const TiltedPhoques::String cCleanPreview = ModDiagnostics::FormatPluginNamesPreview(noisy, 16, 24);
    REQUIRE(cCleanPreview == "EvilFakeLogLine.esp, ... (+1 more)");
}

TEST_CASE("ModPolicy and peer diff stay linear on 4096 distinct shared-prefix plugins", "[encoding.mods]")
{
    const TiltedPhoques::String cPrefix(80, 'a');
    TiltedPhoques::Vector<TiltedPhoques::String> serverMods;
    TiltedPhoques::Vector<Mods::Entry> clientMods;
    TiltedPhoques::Vector<TiltedPhoques::String> peerMods;
    serverMods.reserve(Mods::kMaxEntries);
    clientMods.reserve(Mods::kMaxEntries);
    peerMods.reserve(Mods::kMaxEntries);

    for (size_t i = 0; i < Mods::kMaxEntries; ++i)
    {
        TiltedPhoques::String name = cPrefix + "_" + TiltedPhoques::String(std::to_string(i).c_str()) + ".esl";
        serverMods.push_back(name);
        if (i + 1 < Mods::kMaxEntries)
        {
            Mods::Entry e{};
            e.Filename = name;
            e.Id = static_cast<uint16_t>(i);
            e.IsLite = true;
            clientMods.push_back(std::move(e));
            peerMods.push_back(name);
        }
    }
    Mods::Entry extra{};
    extra.Filename = cPrefix + "_extra.esl";
    extra.Id = 0;
    extra.IsLite = true;
    clientMods.push_back(extra);
    peerMods.push_back(extra.Filename);

    const auto cPolicy = ModDiagnostics::ComputeModPolicyMismatch(serverMods, clientMods);
    REQUIRE(cPolicy.HasMismatch());
    REQUIRE(cPolicy.MissingOnClient.size() == 1);
    REQUIRE(cPolicy.ExtraOnClient.size() == 1);
    REQUIRE(cPolicy.ExtraOnClient[0].Id == 1);

    const auto cPeer = ModDiagnostics::ComputePeerModDiff(serverMods, peerMods);
    REQUIRE(cPeer.HasMismatch());
    REQUIRE(cPeer.MissingOnJoining.size() == 1);
    REQUIRE(cPeer.OnlyOnJoining.size() == 1);
}

TEST_CASE("Full faction snapshot batches fit reliable transport and round-trip", "[encoding.send][factions]")
{
    constexpr size_t cTransportCapacity = 512 * 1024;
    Factions snapshot;
    for (uint32_t index = 0; index < Factions::kMaxEntriesPerList; ++index)
    {
        Faction faction;
        faction.Id = GameId{0xF1230000u + index, 0xF2340000u + index};
        faction.Rank = static_cast<int8_t>(index % 128);
        snapshot.NpcFactions.push_back(faction);
        snapshot.ExtraFactions.push_back(faction);
    }
    REQUIRE(snapshot.FitsWire());

    Factions overflow = snapshot;
    overflow.ExtraFactions.push_back(snapshot.ExtraFactions.front());
    CHECK_FALSE(overflow.FitsWire());

    RequestFactionsChanges request;
    NotifyFactionsChanges notification;
    for (uint32_t index = 0; index < Factions::kSnapshotsPerPacket; ++index)
    {
        const uint32_t id = 0xF3450000u + index;
        request.Changes.emplace(id, snapshot);
        notification.Changes.emplace(id, snapshot);
    }

    auto& allocator = *TiltedPhoques::Allocator::GetDefault();
    const SendBuffer::PacketBuffer clientPacket(request, allocator, cTransportCapacity);
    REQUIRE(clientPacket.IsComplete());
    TiltedPhoques::ViewBuffer clientData(clientPacket.GetData() + 1, clientPacket.Size() - 1);
    TiltedPhoques::Buffer::Reader clientReader(&clientData);
    const auto decodedRequest = ClientMessageFactory{}.Extract(clientReader);
    REQUIRE(decodedRequest);
    REQUIRE(decodedRequest->GetOpcode() == kRequestFactionsChanges);
    CHECK(*static_cast<const RequestFactionsChanges*>(decodedRequest.get()) == request);

    const SendBuffer::PacketBuffer serverPacket(notification, allocator, cTransportCapacity);
    REQUIRE(serverPacket.IsComplete());
    TiltedPhoques::ViewBuffer serverData(serverPacket.GetData() + 1, serverPacket.Size() - 1);
    TiltedPhoques::Buffer::Reader serverReader(&serverData);
    const auto decodedNotification = ServerMessageFactory{}.Extract(serverReader);
    REQUIRE(decodedNotification);
    REQUIRE(decodedNotification->GetOpcode() == kNotifyFactionsChanges);
    CHECK(*static_cast<const NotifyFactionsChanges*>(decodedNotification.get()) == notification);
}

TEST_CASE("Inventory send distinguishes a fixed wire limit from unavailable memory", "[encoding.send][encoding.inventory]")
{
    class UnavailableAllocator final : public TiltedPhoques::Allocator
    {
    public:
        void* Allocate(size_t) noexcept override { return nullptr; }
        void Free(void*) noexcept override {}
        size_t Size(void*) noexcept override { return 0; }
    };

    constexpr size_t cTransportCapacity = 512 * 1024;
    RequestInventoryChanges request{};
    request.ServerId = 42;
    request.OwnershipEpoch = 1;
    request.OperationId = 7;
    request.Item.BaseId = GameId{1, 2};
    request.Item.Count = -1;

    UnavailableAllocator unavailable;
    const SendBuffer::PacketBuffer withoutMemory(request, unavailable, cTransportCapacity);
    REQUIRE_FALSE(withoutMemory.IsComplete());
    CHECK_FALSE(withoutMemory.ExceededCapacity());

    auto& allocator = *TiltedPhoques::Allocator::GetDefault();
    const SendBuffer::PacketBuffer ordinary(request, allocator, cTransportCapacity);
    REQUIRE(ordinary.IsComplete());
    CHECK_FALSE(ordinary.ExceededCapacity());

    auto& effects = request.Item.EnchantData.Effects;
    Inventory::EffectItem effect{};
    effect.Area = 0xF1230000u;
    effect.Duration = 0xF2340000u;
    effect.EffectId = GameId{0xF3450000u, 0xF4560000u};
    effects.resize(32768, effect);
    const SendBuffer::PacketBuffer oversized(request, allocator, cTransportCapacity);
    REQUIRE_FALSE(oversized.IsComplete());
    CHECK(oversized.ExceededCapacity());

    effects.clear();
    const SendBuffer::PacketBuffer retry(request, allocator, cTransportCapacity);
    REQUIRE(retry.IsComplete());
    CHECK_FALSE(retry.ExceededCapacity());
}
