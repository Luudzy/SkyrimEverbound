// AUD-NET-03: element counts in untrusted action-event messages are bounded by the minimum encoded element size.
#include <TiltedCore/Stl.hpp>
#include <TiltedCore/Allocator.hpp>
#include <TiltedCore/Buffer.hpp>
#include <TiltedCore/ViewBuffer.hpp>
#include <TiltedCore/Serialization.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <catch2/catch.hpp>

#include <ChatSanitize.h>
#include <Messages/ClientMessageFactory.h>
#include <Messages/RequestActionEvents.h>
#include <ReadCount.h>

using namespace TiltedPhoques;

namespace
{
size_t WrittenBytes(const Buffer::Writer& acWriter)
{
    return acWriter.GetBytePosition() + (acWriter.GetBitPosition() % 8 ? 1 : 0);
}
} // namespace

TEST_CASE("ActionEvent minimum differential size", "[protocol.amplification]")
{
    // The bound used by the decoders must never exceed what the encoder can produce, or valid packets would be rejected.
    Buffer buffer(256);
    Buffer::Writer writer(&buffer);
    ActionEvent{}.GenerateDifferential(ActionEvent{}, writer);
    REQUIRE(writer.GetBitPosition() == ActionEvent::kMinDifferentialBits);

    ActionEvent busy;
    busy.Tick = 123456;
    busy.ActionId = 0x1234;
    busy.State1 = 7;
    Buffer busyBuffer(256);
    Buffer::Writer busyWriter(&busyBuffer);
    busy.GenerateDifferential(ActionEvent{}, busyWriter);
    REQUIRE(busyWriter.GetBitPosition() > ActionEvent::kMinDifferentialBits);
}

TEST_CASE("Bounded count honours the minimum element size", "[protocol.amplification]")
{
    Buffer buffer(256);
    Buffer::Writer writer(&buffer);
    Serialization::WriteVarInt(writer, 1000);
    for (int i = 0; i < 100; ++i)
        writer.WriteBits(0, 8);
    const size_t cBytes = WrittenBytes(writer);

    ViewBuffer view(const_cast<uint8_t*>(buffer.GetData()), cBytes);
    {
        Buffer::Reader reader(&view);
        t_readViolation = false;
        const ReadLimitScope scope(static_cast<uint64_t>(cBytes) * 8u);
        REQUIRE(ReadBoundedCount(reader, 16) == 800 / 16);
        REQUIRE(t_readViolation);
        t_readViolation = false;
    }
    {
        // The one-bit form keeps its previous behaviour.
        Buffer::Reader reader(&view);
        const ReadLimitScope scope(static_cast<uint64_t>(cBytes) * 8u);
        REQUIRE(ReadBoundedCount(reader) == 800);
        t_readViolation = false;
    }
}

TEST_CASE("Forged action counts cannot size large allocations", "[protocol.amplification]")
{
    // A count claiming 2^30 actions followed by 4 KiB of zeros. With a one-bit bound the decoder resized to 32768
    // ActionEvents before the strict decode rejected the packet; now it is bounded by 16 bits per action.
    constexpr size_t cPaddingBytes = 4096;
    Buffer buffer(cPaddingBytes + 64);
    Buffer::Writer writer(&buffer);
    Serialization::WriteVarInt(writer, 1);       // actors
    Serialization::WriteVarInt(writer, 7);       // server id
    Serialization::WriteVarInt(writer, 1u << 30); // forged action count
    const size_t cHeaderBytes = WrittenBytes(writer);
    for (size_t i = 0; i < cPaddingBytes; ++i)
        writer.WriteBits(0, 8);
    const size_t cBytes = WrittenBytes(writer);

    ViewBuffer view(const_cast<uint8_t*>(buffer.GetData()), cBytes);
    Buffer::Reader reader(&view);
    RequestActionEvents decoded;
    t_readViolation = false;
    {
        const ReadLimitScope scope(static_cast<uint64_t>(cBytes) * 8u);
        decoded.DeserializeRaw(reader);
    }
    REQUIRE(t_readViolation);
    t_readViolation = false;

    REQUIRE(decoded.Actions.size() == 1);
    const auto cRemainingBits = (cBytes - cHeaderBytes) * 8u;
    REQUIRE(decoded.Actions[7].size() <= cRemainingBits / ActionEvent::kMinDifferentialBits);
    REQUIRE(decoded.Actions[7].size() < cRemainingBits); // the old one-bit bound

    // And the real factory rejects it.
    Buffer framed(cBytes + 8);
    Buffer::Writer framedWriter(&framed);
    framedWriter.WriteBits(kRequestActionEvents, 8);
    for (size_t i = 0; i < cBytes; ++i)
        framedWriter.WriteBits(buffer.GetData()[i], 8);
    ViewBuffer framedView(const_cast<uint8_t*>(framed.GetData()), WrittenBytes(framedWriter));
    Buffer::Reader framedReader(&framedView);
    REQUIRE_FALSE(ClientMessageFactory{}.Extract(framedReader));
}

TEST_CASE("Densest valid action packets still decode", "[protocol.amplification]")
{
    // All-default actions encode to exactly kMinDifferentialBits each: the tightest valid case for the new bound.
    RequestActionEvents request;
    request.HasOwnershipEpochs = false;
    auto& actions = request.Actions[42];
    actions.resize(512);

    Buffer buffer(64 * 1024);
    Buffer::Writer writer(&buffer);
    request.Serialize(writer);

    ViewBuffer view(const_cast<uint8_t*>(buffer.GetData()), WrittenBytes(writer));
    Buffer::Reader reader(&view);
    auto pMessage = ClientMessageFactory{}.Extract(reader);
    REQUIRE(pMessage);
    REQUIRE(pMessage->GetOpcode() == kRequestActionEvents);
    const auto* pDecoded = static_cast<const RequestActionEvents*>(pMessage.get());
    REQUIRE(pDecoded->Actions.at(42).size() == 512);
}

TEST_CASE("Relayed chat text has a fixed size limit", "[chat.sanitize]")
{
    REQUIRE(Chat::IsRelayableLength(0));
    REQUIRE(Chat::IsRelayableLength(Chat::kMaxRelayedTextBytes));
    REQUIRE_FALSE(Chat::IsRelayableLength(Chat::kMaxRelayedTextBytes + 1));
    REQUIRE_FALSE(Chat::IsRelayableLength(512 * 1024));
}

TEST_CASE("Player names are bounded at a UTF-8 boundary", "[chat.sanitize]")
{
    // EVB-REV-NET0304-01 F1: the relayed username has its own cap.
    STATIC_REQUIRE(Chat::kMaxPlayerNameBytes < Chat::kMaxRelayedTextBytes);

    const std::string cShort = "Dovahkiin";
    REQUIRE(Chat::Utf8PrefixLength(cShort, Chat::kMaxPlayerNameBytes) == cShort.size());
    REQUIRE(Chat::Utf8PrefixLength({}, Chat::kMaxPlayerNameBytes) == 0);

    const std::string cExact(Chat::kMaxPlayerNameBytes, 'a');
    REQUIRE(Chat::Utf8PrefixLength(cExact, Chat::kMaxPlayerNameBytes) == Chat::kMaxPlayerNameBytes);

    const std::string cHuge(512 * 1024, 'x');
    REQUIRE(Chat::Utf8PrefixLength(cHuge, Chat::kMaxPlayerNameBytes) == Chat::kMaxPlayerNameBytes);

    // 127 ASCII bytes then a 3-byte sequence (U+20AC): cutting at 128 would split it, so the prefix stops at 127.
    std::string split(Chat::kMaxPlayerNameBytes - 1, 'a');
    split += "\xE2\x82\xAC";
    split += "tail";
    REQUIRE(Chat::Utf8PrefixLength(split, Chat::kMaxPlayerNameBytes) == Chat::kMaxPlayerNameBytes - 1);

    // A whole sequence that ends exactly at the limit is kept.
    std::string whole(Chat::kMaxPlayerNameBytes - 3, 'a');
    whole += "\xE2\x82\xAC";
    whole += "tail";
    REQUIRE(Chat::Utf8PrefixLength(whole, Chat::kMaxPlayerNameBytes) == Chat::kMaxPlayerNameBytes);

    // Invalid input made only of continuation bytes yields an empty prefix rather than running past the limit.
    const std::string cContinuations(Chat::kMaxPlayerNameBytes + 8, '\x80');
    REQUIRE(Chat::Utf8PrefixLength(cContinuations, Chat::kMaxPlayerNameBytes) == 0);

}
