// EVB-NET-01 / ADR-0012: offline robustness checks of the real ClientMessageFactory. No game, no network.
#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <catch2/catch.hpp>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <type_traits>

#include <Messages/ClientMessageFactory.h>
#include <Messages/ServerMessageFactory.h>
#include <Messages/ActivateRequest.h>
#include <Messages/AssignCharacterResponse.h>
#include <ReadCount.h>
#include <Protocol.h>

using namespace TiltedPhoques;

namespace
{
uint64_t EnvNumber(const char* aName, uint64_t aDefault)
{
    const char* value = std::getenv(aName);
    return value ? std::strtoull(value, nullptr, 0) : aDefault;
}

template <class Factory, uint8_t OpcodeMax>
void FuzzFactory(const char* aLabel)
{
    // Seeded so a failure is reproducible: EVB_FUZZ_SEED / EVB_FUZZ_ROUNDS widen the campaign.
    std::mt19937_64 rng(EnvNumber("EVB_FUZZ_SEED", 0xE7B0u));
    const uint64_t rounds = EnvNumber("EVB_FUZZ_ROUNDS", 400);
    const Factory factory;
    uint64_t parsed = 0, rejected = 0;

    for (uint64_t round = 0; round < rounds; ++round)
    {
        for (uint8_t opcode = 0; opcode < OpcodeMax; ++opcode)
        {
            const size_t payload = rng() % 193;
            Vector<uint8_t> bytes(1 + payload);
            bytes[0] = opcode;
            for (size_t i = 1; i < bytes.size(); ++i)
                bytes[i] = static_cast<uint8_t>(rng());

            if (std::getenv("EVB_FUZZ_TRACE"))
            {
                std::fprintf(stderr, "%s op=%u len=%zu round=%llu:", aLabel, opcode, bytes.size(), static_cast<unsigned long long>(round));
                for (auto b : bytes)
                    std::fprintf(stderr, "%02x", b);
                std::fputc('\n', stderr);
                std::fflush(stderr);
            }
            ViewBuffer view(bytes.data(), bytes.size());
            Buffer::Reader reader(&view);
            auto message = factory.Extract(reader);
            (message ? parsed : rejected)++;
        }
    }
    // Reaching this line means no crash, no hang and no unbounded allocation.
    INFO(aLabel << " parsed=" << parsed << " rejected=" << rejected);
    REQUIRE(parsed + rejected == rounds * OpcodeMax);
}
} // namespace

TEST_CASE("Client factory survives random packets", "[protocol.robustness]")
{
    FuzzFactory<ClientMessageFactory, kClientOpcodeMax>("client");
}

TEST_CASE("Server factory survives random packets", "[protocol.robustness]")
{
    FuzzFactory<ServerMessageFactory, kServerOpcodeMax>("server");
}

TEST_CASE("Truncated packet is rejected", "[protocol.robustness]")
{
    // EVB-NET-01 N2: DeserializeRaw ignores ReadBits results and the TiltedCore reader has no failure state, so a short
    // packet used to be accepted with zeroed fields. The factories now decode strictly (DecodeStrict in ReadCount.h) and
    // reject any message whose decoder read past the real end of the payload. This is a real gate, not an expected failure.
    ActivateRequest request;
    request.Id = GameId(0x100, 0x2000);
    request.CellId = GameId(0x100, 0x3000);
    request.ActivatorId = 0x1234;
    request.PreActivationOpenState = 3;

    Buffer full(256);
    Buffer::Writer writer(&full);
    request.Serialize(writer);
    const size_t total = writer.GetBytePosition() + (writer.GetBitPosition() % 8 ? 1 : 0);
    REQUIRE(total > 2);

    const ClientMessageFactory factory;
    size_t acceptedTruncations = 0;
    for (size_t cut = 1; cut < total; ++cut)
    {
        ViewBuffer view(const_cast<uint8_t*>(full.GetData()), cut);
        Buffer::Reader reader(&view);
        if (factory.Extract(reader))
            ++acceptedTruncations;
    }
    INFO("accepted " << acceptedTruncations << " of " << total - 1 << " truncations");
    REQUIRE(acceptedTruncations == 0);
}

TEST_CASE("A zero-bit read limit hides the backing buffer", "[protocol.readlimit]")
{
    Buffer buffer(16);
    Buffer::Reader reader(&buffer);
    const uint64_t originalLimit = ReaderTotalBits(reader);

    {
        const ReadLimitScope outer(8);
        REQUIRE(HasRemainingBits(reader, 8));
        {
            const ReadLimitScope empty(0);
            REQUIRE(ReaderTotalBits(reader) == 0);
            REQUIRE_FALSE(HasRemainingBits(reader, 1));
        }
        REQUIRE(ReaderTotalBits(reader) == 8);
    }
    REQUIRE(ReaderTotalBits(reader) == originalLimit);
}

TEST_CASE("Bounded string reader matches the library wire format", "[protocol.robustness]")
{
    for (const char* text : {"", "a", "Hello", "a longer string with spaces and 123"})
    for (const size_t prefixBits : {0u, 1u, 3u, 7u}) // the string may start at any bit offset
    {
        Buffer buff(256);
        Buffer::Writer writer(&buff);
        if (prefixBits)
            writer.WriteBits(0x55, prefixBits);
        Serialization::WriteString(writer, String(text));
        Serialization::WriteVarInt(writer, 0x1234); // sentinel after the string

        Buffer::Reader viaLibrary(&buff);
        uint64_t skip = 0;
        if (prefixBits)
            viaLibrary.ReadBits(skip, prefixBits);
        const String expected = Serialization::ReadString(viaLibrary);
        Buffer::Reader viaBounded(&buff);
        if (prefixBits)
            viaBounded.ReadBits(skip, prefixBits);
        const String actual = ReadBoundedString(viaBounded);

        INFO("text='" << text << "' lib='" << expected.c_str() << "' bounded='" << actual.c_str() << "'");
        REQUIRE(actual == expected);
        REQUIRE(viaBounded.GetBitPosition() == viaLibrary.GetBitPosition());
        REQUIRE(Serialization::ReadVarInt(viaBounded) == 0x1234);
    }
}

namespace
{
// Re-serializes messages the factory accepted (structurally valid by construction), then mutates the bytes with
// varint extremes, bit flips, truncation and duplication, and decodes again. Catches forged-count/length defects that
// pure random data rarely reaches because the opcode-specific prefix has to be valid first.
template <class Factory, class Message, uint8_t OpcodeMax>
void MutateFactory(const char* aLabel)
{
    std::mt19937_64 rng(EnvNumber("EVB_FUZZ_SEED", 0xE7B1u));
    const uint64_t rounds = EnvNumber("EVB_FUZZ_ROUNDS", 200);
    const Factory factory;
    static constexpr uint8_t kExtremes[] = {0x00, 0x01, 0x7F, 0x80, 0xFF, 0xFE, 0x0F, 0xF0};
    uint64_t seeds = 0, decoded = 0;

    for (uint64_t round = 0; round < rounds; ++round)
    {
        for (uint8_t opcode = 0; opcode < OpcodeMax; ++opcode)
        {
            Vector<uint8_t> bytes(1 + rng() % 96);
            bytes[0] = opcode;
            for (size_t i = 1; i < bytes.size(); ++i)
                bytes[i] = static_cast<uint8_t>(rng());

            ViewBuffer view(bytes.data(), bytes.size());
            Buffer::Reader reader(&view);
            auto message = factory.Extract(reader);
            if (!message)
                continue;

            Buffer out(2048);
            Buffer::Writer writer(&out);
            message->Serialize(writer);
            const size_t written = writer.GetBytePosition() + (writer.GetBitPosition() % 8 ? 1 : 0);
            if (written == 0 || written > out.GetSize())
                continue;
            ++seeds;

            for (int variant = 0; variant < 24; ++variant)
            {
                Vector<uint8_t> mutated(out.GetData(), out.GetData() + written);
                switch (rng() % 5)
                {
                case 0: // overwrite a run with varint extremes
                {
                    const size_t start = 1 + rng() % (mutated.size() > 1 ? mutated.size() - 1 : 1);
                    for (size_t i = start; i < mutated.size() && i < start + 1 + rng() % 6; ++i)
                        mutated[i] = kExtremes[rng() % sizeof(kExtremes)];
                    break;
                }
                case 1: // flip bits
                    for (int n = 0; n < 1 + static_cast<int>(rng() % 4); ++n)
                        mutated[1 + rng() % (mutated.size() > 1 ? mutated.size() - 1 : 1)] ^= static_cast<uint8_t>(1u << (rng() % 8));
                    break;
                case 2: // truncate
                    mutated.resize(1 + rng() % mutated.size());
                    break;
                case 3: // duplicate the tail
                    mutated.insert(mutated.end(), mutated.begin() + mutated.size() / 2, mutated.end());
                    break;
                default: // forge a 5-byte varint (~2^35) at a random offset
                {
                    const size_t at = 1 + rng() % (mutated.size() > 1 ? mutated.size() - 1 : 1);
                    for (size_t i = 0; i < 4 && at + i < mutated.size(); ++i)
                        mutated[at + i] = 0xFF;
                    if (at + 4 < mutated.size())
                        mutated[at + 4] = 0x7F;
                    break;
                }
                }

                if (std::getenv("EVB_FUZZ_TRACE"))
                {
                    std::fprintf(stderr, "%s-mut op=%u:", aLabel, opcode);
                    for (auto b : mutated)
                        std::fprintf(stderr, "%02x", b);
                    std::fputc('\n', stderr);
                    std::fflush(stderr);
                }
                ViewBuffer mview(mutated.data(), mutated.size());
                Buffer::Reader mreader(&mview);
                if (factory.Extract(mreader))
                    ++decoded;
            }
        }
    }
    INFO(aLabel << " seeds=" << seeds << " decoded=" << decoded);
    REQUIRE(seeds > 0);
}
} // namespace

TEST_CASE("Client factory survives mutated valid packets", "[protocol.robustness]")
{
    MutateFactory<ClientMessageFactory, ClientMessage, kClientOpcodeMax>("client");
}

TEST_CASE("Server factory survives mutated valid packets", "[protocol.robustness]")
{
    MutateFactory<ServerMessageFactory, ServerMessage, kServerOpcodeMax>("server");
}

TEST_CASE("Handshake carries protocol version and tolerates legacy peers", "[protocol.version]")
{
    AuthenticationRequest request;
    request.Token = "pw";
    request.Version = "abc123";
    request.Username = "tester";
    request.Level = 7;
    REQUIRE(request.ProtocolVersion == kProtocolVersion);

    Buffer full(512);
    Buffer::Writer writer(&full);
    request.Serialize(writer);
    const size_t total = writer.GetBytePosition() + (writer.GetBitPosition() % 8 ? 1 : 0);

    const ClientMessageFactory factory;

    SECTION("new format round-trips the version fields")
    {
        ViewBuffer view(const_cast<uint8_t*>(full.GetData()), total);
        Buffer::Reader reader(&view);
        auto decoded = CastUnique<AuthenticationRequest>(factory.Extract(reader));
        REQUIRE(decoded);
        CHECK(decoded->ProtocolVersion == kProtocolVersion);
        CHECK(decoded->Capabilities == kProtocolCapabilities);
        CHECK(decoded->Username == "tester");
        CHECK(decoded->Level == 7);
    }

    SECTION("legacy packet (the two trailing varints removed) decodes as protocol 0")
    {
        // Both trailing fields are varints. The capability set grew past 7 bits (kCapEnvironmentalHit), so its width is computed.
        const auto varintBytes = [](uint64_t aValue) { size_t bytes = 1; while (aValue >= 0x80) { aValue >>= 7; ++bytes; } return bytes; };
        const size_t trailing = varintBytes(kProtocolVersion) + varintBytes(kProtocolCapabilities);
        ViewBuffer view(const_cast<uint8_t*>(full.GetData()), total - trailing);
        Buffer::Reader reader(&view);
        auto decoded = CastUnique<AuthenticationRequest>(factory.Extract(reader));
        REQUIRE(decoded);
        CHECK(decoded->ProtocolVersion == 0);
        CHECK(decoded->Capabilities == 0);
        CHECK(decoded->Username == "tester");
        CHECK(decoded->Version == "abc123");
        CHECK(decoded->Level == 7);
    }
}

TEST_CASE("NotifyServerShutdown round-trips and is gated by capability", "[protocol.shutdown]")
{
    NotifyServerShutdown notice;
    notice.GraceMs = 500;

    Buffer buff(64);
    Buffer::Writer writer(&buff);
    notice.Serialize(writer);

    Buffer::Reader reader(&buff);
    const ServerMessageFactory factory;
    auto decoded = factory.Extract(reader);
    REQUIRE(decoded);
    REQUIRE(decoded->GetOpcode() == kNotifyServerShutdown);
    CHECK(static_cast<NotifyServerShutdown*>(decoded.get())->GraceMs == 500);

    // The advertised bit is what lets a sender use the message; a legacy peer (capabilities 0) never gets it.
    CHECK((kProtocolCapabilities & kCapServerShutdownNotice) != 0);
    CHECK((uint64_t(0) & kProtocolCapabilities & kCapServerShutdownNotice) == 0);
}

TEST_CASE("Protagonist mode survives login and live settings changes", "[protocol.protagonist]")
{
    const ServerMessageFactory factory;
    const auto checkSettings = [&](auto& message)
    {
        for (bool enabled : {false, true})
        {
            message.Settings.ProtagonistMode = enabled;
            Buffer buffer(512);
            Buffer::Writer writer(&buffer);
            message.Serialize(writer);
            const size_t bytes = (writer.GetBitPosition() + 7) / 8;
            REQUIRE(bytes > 1);

            for (bool legacy : {false, true})
            {
                // Both predecessors end immediately before the one-byte mode field.
                ViewBuffer packet(const_cast<uint8_t*>(buffer.GetData()), bytes - (legacy ? 1 : 0));
                Buffer::Reader reader(&packet);
                auto decoded = factory.Extract(reader);
                REQUIRE(decoded);
                REQUIRE(decoded->GetOpcode() == message.GetOpcode());
                using MessageType = std::remove_reference_t<decltype(message)>;
                const auto& result = *static_cast<const MessageType*>(decoded.get());
                CHECK(result.Settings.ProtagonistMode == (enabled && !legacy));
                CHECK(result.Settings.Difficulty == 4);
                if constexpr (std::is_same_v<MessageType, AuthenticationResponse>)
                {
                    CHECK(result.PlayerId == 300);
                    CHECK(result.Capabilities == (kProtocolCapabilities & ~kCapInventoryTransfer));
                }
            }
        }
    };

    AuthenticationResponse login;
    login.Type = AuthenticationResponse::ResponseType::kAccepted;
    login.PlayerId = 300;
    login.Settings.Difficulty = 4;
    login.Capabilities = kProtocolCapabilities & ~kCapInventoryTransfer;
    checkSettings(login);

    // v7 login carries TransferSession alongside ProtagonistMode.
    AuthenticationResponse loginV7;
    loginV7.Type = AuthenticationResponse::ResponseType::kAccepted;
    loginV7.PlayerId = 300;
    loginV7.Settings.Difficulty = 4;
    loginV7.Settings.ProtagonistMode = true;
    loginV7.Capabilities = kProtocolCapabilities;
    loginV7.TransferSession = {0x1111, 0x2222, 0x3333};
    Buffer v7Buf(512);
    Buffer::Writer v7Writer(&v7Buf);
    loginV7.Serialize(v7Writer);
    ViewBuffer v7View(const_cast<uint8_t*>(v7Buf.GetData()), (v7Writer.GetBitPosition() + 7) / 8);
    Buffer::Reader v7Reader(&v7View);
    auto v7Decoded = factory.Extract(v7Reader);
    REQUIRE(v7Decoded);
    const auto& v7Result = *static_cast<const AuthenticationResponse*>(v7Decoded.get());
    CHECK(v7Result.Settings.ProtagonistMode);
    CHECK(v7Result.Capabilities == kProtocolCapabilities);
    CHECK(v7Result.TransferSession == loginV7.TransferSession);

    NotifySettingsChange update;
    update.Settings.Difficulty = 4;
    checkSettings(update);
}

TEST_CASE("Populated character inventory survives server message decoding", "[protocol.inventory]")
{
    AssignCharacterResponse snapshot;
    snapshot.ServerId = 0x102304;
    snapshot.OwnershipEpoch = 257;
    auto& inventory = snapshot.CurrentInventory;
    auto& weapon = inventory.Entries.emplace_back();
    weapon.BaseId = GameId(1, 0x156);
    weapon.Count = 1;
    weapon.ExtraWornLeft = true;
    weapon.ExtraEnchantId = GameId(2, 0x178);
    weapon.ExtraEnchantCharge = 512;
    weapon.EnchantData.IsWeapon = true;
    weapon.EnchantData.Effects.push_back({12.5f, 3, 20, 8.0f, GameId(2, 0x179)});
    auto& consumable = inventory.Entries.emplace_back();
    consumable.BaseId = GameId(0, 0x201);
    consumable.Count = 300;
    inventory.CurrentMagicEquipment.RightHandSpell = GameId(3, 0x350);
    inventory.CurrentMagicEquipment.Shout = GameId(0, 0x351);

    Buffer buffer(1024);
    Buffer::Writer writer(&buffer);
    snapshot.Serialize(writer);
    ViewBuffer packet(const_cast<uint8_t*>(buffer.GetData()), (writer.GetBitPosition() + 7) / 8);
    Buffer::Reader reader(&packet);
    const ServerMessageFactory factory;
    auto decoded = factory.Extract(reader);
    REQUIRE(decoded);
    REQUIRE(decoded->GetOpcode() == AssignCharacterResponse::Opcode);
    const auto& result = *static_cast<const AssignCharacterResponse*>(decoded.get());
    CHECK(result == snapshot);

    REQUIRE(result.CurrentInventory.Entries.size() == 2);
    const auto& enchantment = result.CurrentInventory.Entries.front().EnchantData;
    CHECK(enchantment.IsWeapon);
    REQUIRE(enchantment.Effects.size() == 1);
    const auto& effect = enchantment.Effects.front();
    CHECK(effect.Magnitude == 12.5f);
    CHECK(effect.Area == 3);
    CHECK(effect.Duration == 20);
    CHECK(effect.RawCost == 8.0f);
    CHECK(effect.EffectId == GameId(2, 0x179));
}

TEST_CASE("Inventory recovery messages preserve actor identity and revision", "[protocol.inventory]")
{
    auto roundTrip = [](const auto& aMessage, const auto& aFactory)
    {
        Buffer buffer(512);
        Buffer::Writer writer(&buffer);
        aMessage.Serialize(writer);
        ViewBuffer packet(const_cast<uint8_t*>(buffer.GetData()), (writer.GetBitPosition() + 7) / 8);
        Buffer::Reader reader(&packet);
        auto result = aFactory.Extract(reader);
        REQUIRE(result);
        REQUIRE(result->GetOpcode() == aMessage.Opcode);
        using MessageType = std::decay_t<decltype(aMessage)>;
        return CastUnique<MessageType>(std::move(result));
    };

    RequestInventorySnapshot request;
    request.ServerId = 0x01700041;
    request.OwnershipEpoch = 17;
    request.Cookie = 0x102304;
    const auto decodedRequest = roundTrip(request, ClientMessageFactory{});
    CHECK(decodedRequest->ServerId == request.ServerId);
    CHECK(decodedRequest->OwnershipEpoch == request.OwnershipEpoch);
    CHECK(decodedRequest->Cookie == request.Cookie);

    NotifyInventorySnapshot response;
    response.ServerId = request.ServerId;
    response.OwnershipEpoch = request.OwnershipEpoch;
    response.Cookie = request.Cookie;
    response.Revision = 0x123456789a;
    auto& item = response.CurrentInventory.Entries.emplace_back();
    item.BaseId = GameId(2, 0x413);
    item.Count = 3;
    item.ExtraWorn = true;
    const auto decodedResponse = roundTrip(response, ServerMessageFactory{});
    CHECK(decodedResponse->ServerId == request.ServerId);
    CHECK(decodedResponse->OwnershipEpoch == request.OwnershipEpoch);
    CHECK(decodedResponse->Cookie == request.Cookie);
    CHECK(decodedResponse->Revision == response.Revision);
    CHECK(decodedResponse->CurrentInventory == response.CurrentInventory);
}


TEST_CASE("Movement factories accept legacy payloads and validate epoch trailers", "[protocol.movement]")
{
    const auto check = [](auto aMessage, const auto& aFactory)
    {
        constexpr uint32_t cActor = 0x1700041u;
        aMessage.Tick = 101;
        aMessage.Updates[cActor].CellId = GameId(0, 0x9644);
        const auto decode = [&aFactory](Buffer& aBuffer, size_t aBytes)
        {
            ViewBuffer packet(aBuffer.GetWriteData(), aBytes);
            Buffer::Reader reader(&packet);
            return aFactory.Extract(reader);
        };

        Buffer legacy(512);
        Buffer::Writer legacyWriter(&legacy);
        aMessage.Serialize(legacyWriter);
        auto decoded = decode(legacy, legacyWriter.Size());
        REQUIRE(decoded);
        CHECK(*CastUnique<decltype(aMessage)>(std::move(decoded)) == aMessage);

        Buffer current(512);
        Buffer::Writer currentWriter(&current);
        aMessage.OwnershipEpochs[cActor] = 300;
        aMessage.Serialize(currentWriter);
        decoded = decode(current, currentWriter.Size());
        REQUIRE(decoded);
        CHECK(*CastUnique<decltype(aMessage)>(std::move(decoded)) == aMessage);
        CHECK_FALSE(decode(current, currentWriter.Size() - 1));

        // The tail must refer to a snapshot carried in this same packet.
        Buffer unrelated(512);
        Buffer::Writer unrelatedWriter(&unrelated);
        aMessage.OwnershipEpochs.clear();
        aMessage.OwnershipEpochs[cActor + 1] = 300;
        aMessage.Serialize(unrelatedWriter);
        CHECK_FALSE(decode(unrelated, unrelatedWriter.Size()));
    };

    check(ClientReferencesMoveRequest{}, ClientMessageFactory{});
    check(ServerReferencesMoveRequest{}, ServerMessageFactory{});
}
