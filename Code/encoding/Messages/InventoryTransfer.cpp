#include <Messages/InventoryTransfer.h>
#include <ReadCount.h>
#include <TiltedCore/ViewBuffer.hpp>

#include <algorithm>
#include <array>
#include <limits>

namespace
{
constexpr uint32_t kMaxCount = std::numeric_limits<int32_t>::max();
constexpr size_t kTransferWireBytes = 4096; // A 64-effect stack stays below 3 KiB.

uint32_t ReadTransferField(TiltedPhoques::Buffer::Reader& aReader,
                           uint32_t aMax = std::numeric_limits<uint32_t>::max()) noexcept
{
    const uint64_t cValue = Serialization::ReadVarInt(aReader);
    if (cValue > aMax)
    {
        NoteReadViolation();
        return 0;
    }
    return static_cast<uint32_t>(cValue);
}

// Keep the shared inventory codec compatible with earlier messages. The fixed v7
// packets require canonical field widths, including every GameId and signed extra.
template <class TMessage>
void RequireCanonicalTransfer(TiltedPhoques::Buffer::Reader& aReader, size_t aStart,
                              const TMessage& acMessage) noexcept
{
    const size_t cEnd = aReader.GetBitPosition();
    if (cEnd > ReaderTotalBits(aReader) || ReaderTotalBits(aReader) - cEnd >= 8 ||
        cEnd - aStart > (kTransferWireBytes - 1) * 8)
    {
        NoteReadViolation();
        return;
    }

    std::array<uint8_t, kTransferWireBytes> bytes{};
    TiltedPhoques::ViewBuffer buffer(bytes.data(), bytes.size());
    TiltedPhoques::Buffer::Writer writer(&buffer);
    const size_t cStartOffset = aStart % 8;
    if (cStartOffset != 0)
        writer.WriteBits(0, cStartOffset);
    acMessage.SerializeRaw(writer);
    if (writer.GetBitPosition() - cStartOffset != cEnd - aStart)
    {
        NoteReadViolation();
        return;
    }

    TiltedPhoques::Buffer::Reader expected(&buffer);
    TiltedPhoques::Buffer::Reader actual(aReader.GetBuffer());
    actual.Advance(aStart / 8);
    uint64_t ignored = 0;
    if (cStartOffset != 0)
    {
        expected.ReadBits(ignored, cStartOffset);
        actual.ReadBits(ignored, cStartOffset);
    }
    size_t remaining = cEnd - aStart;
    while (remaining != 0)
    {
        const size_t cBits = std::min<size_t>(remaining, 64);
        uint64_t expectedBits = 0, actualBits = 0;
        if (!expected.ReadBits(expectedBits, cBits) || !actual.ReadBits(actualBits, cBits) ||
            expectedBits != actualBits)
        {
            NoteReadViolation();
            return;
        }
        remaining -= cBits;
    }
}
}

void InventoryTransfer::Endpoint::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
}

void InventoryTransfer::Endpoint::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerId = ReadTransferField(aReader);
    OwnershipEpoch = ReadTransferField(aReader);
}

void InventoryTransfer::SessionToken::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, SessionId);
    Serialization::WriteVarInt(aWriter, SecretHigh);
    Serialization::WriteVarInt(aWriter, SecretLow);
}

void InventoryTransfer::SessionToken::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    SessionId = Serialization::ReadVarInt(aReader);
    SecretHigh = Serialization::ReadVarInt(aReader);
    SecretLow = Serialization::ReadVarInt(aReader);
    if (!IsValid())
        NoteReadViolation();
}

void InventoryTransfer::Identity::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, SessionId);
    Serialization::WriteVarInt(aWriter, OperationId);
    Source.Serialize(aWriter);
    Destination.Serialize(aWriter);
}

void InventoryTransfer::Identity::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    SessionId = Serialization::ReadVarInt(aReader);
    OperationId = Serialization::ReadVarInt(aReader);
    Source.Deserialize(aReader);
    Destination.Deserialize(aReader);
    if (SessionId == 0 || OperationId == 0)
        NoteReadViolation();
}

void InventoryTransfer::StackState::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, Revision);
    Serialization::WriteVarInt(aWriter, Count);
}

void InventoryTransfer::StackState::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    Revision = Serialization::ReadVarInt(aReader);
    Count = ReadTransferField(aReader, kMaxCount);
}

void RequestInventoryTransfer::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Transfer.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, Quantity);
    Stack.Serialize(aWriter);
}

void RequestInventoryTransfer::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    const size_t cStart = aReader.GetBitPosition();
    Transfer.Deserialize(aReader);
    Quantity = ReadTransferField(aReader, kMaxCount);
    Stack.Deserialize(aReader, InventoryTransfer::kMaxStackEffects);
    if (Quantity == 0 || Stack.Count != 0 || t_readViolation)
    {
        NoteReadViolation();
        return;
    }
    RequireCanonicalTransfer(aReader, cStart, *this);
}

bool RequestInventoryTransfer::SameIntent(const RequestInventoryTransfer& acOther) const noexcept
{
    if (Transfer != acOther.Transfer || Quantity != acOther.Quantity ||
        Stack.EnchantData.Effects.size() > InventoryTransfer::kMaxStackEffects ||
        acOther.Stack.EnchantData.Effects.size() > InventoryTransfer::kMaxStackEffects)
        return false;

    // The server retains terminal rejection receipts too. Float comparison cannot
    // recognize a retry of the original NaN-bearing request, but the wire can.
    std::array<uint8_t, kTransferWireBytes> bytes{}, otherBytes{};
    TiltedPhoques::ViewBuffer buffer(bytes.data(), bytes.size());
    TiltedPhoques::ViewBuffer otherBuffer(otherBytes.data(), otherBytes.size());
    TiltedPhoques::Buffer::Writer writer(&buffer);
    TiltedPhoques::Buffer::Writer otherWriter(&otherBuffer);
    Stack.Serialize(writer);
    acOther.Stack.Serialize(otherWriter);
    return writer.GetBitPosition() == otherWriter.GetBitPosition() &&
           std::equal(bytes.begin(), bytes.begin() + writer.Size(), otherBytes.begin());
}

void RequestInventoryTransferRecovery::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    OriginalSession.Serialize(aWriter);
    OriginalRequest.SerializeRaw(aWriter);
}

void RequestInventoryTransferRecovery::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    const size_t cStart = aReader.GetBitPosition();
    OriginalSession.Deserialize(aReader);
    OriginalRequest.DeserializeRaw(aReader);
    if (OriginalRequest.Transfer.SessionId != OriginalSession.SessionId)
        NoteReadViolation();
    if (!t_readViolation)
        RequireCanonicalTransfer(aReader, cStart, *this);
}

void InventoryTransferApplied::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Transfer.Serialize(aWriter);
}

void InventoryTransferApplied::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);
    const size_t cStart = aReader.GetBitPosition();
    Transfer.Deserialize(aReader);
    if (!t_readViolation)
        RequireCanonicalTransfer(aReader, cStart, *this);
}

void NotifyInventoryTransferResult::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Transfer.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, static_cast<uint8_t>(Result));
    Serialization::WriteVarInt(aWriter, AppliedQuantity);
    Serialization::WriteBool(aWriter, Source.has_value());
    Serialization::WriteBool(aWriter, Destination.has_value());
    if (Source)
        Source->Serialize(aWriter);
    if (Destination)
        Destination->Serialize(aWriter);
}

void NotifyInventoryTransferResult::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    const size_t cStart = aReader.GetBitPosition();
    Transfer.Deserialize(aReader);
    Result = static_cast<InventoryTransfer::Result>(
        ReadTransferField(aReader, static_cast<uint8_t>(InventoryTransfer::Result::RecoveryRequired)));
    AppliedQuantity = ReadTransferField(aReader, kMaxCount);
    const bool cHasSource = Serialization::ReadBool(aReader);
    const bool cHasDestination = Serialization::ReadBool(aReader);
    Source.reset();
    Destination.reset();
    if (cHasSource)
        Source.emplace().Deserialize(aReader);
    if (cHasDestination)
        Destination.emplace().Deserialize(aReader);
    if (Result == InventoryTransfer::Result::Applied)
    {
        if (AppliedQuantity == 0 || !Source || !Destination || Source->Revision == 0 ||
            Destination->Revision == 0 || Destination->Count < AppliedQuantity)
            NoteReadViolation();
    }
    else if (AppliedQuantity != 0 || (Result == InventoryTransfer::Result::RecoveryRequired && (Source || Destination)))
    {
        NoteReadViolation();
    }
    if (!t_readViolation)
        RequireCanonicalTransfer(aReader, cStart, *this);
}


void NotifyInventoryTransferObservation::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Stack.Serialize(aWriter);
    Serialization::WriteBool(aWriter, Source.has_value());
    Serialization::WriteBool(aWriter, Destination.has_value());
    if (Source)
    {
        Source->Binding.Serialize(aWriter);
        Source->Stack.Serialize(aWriter);
    }
    if (Destination)
    {
        Destination->Binding.Serialize(aWriter);
        Destination->Stack.Serialize(aWriter);
    }
}

void NotifyInventoryTransferObservation::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    const size_t cStart = aReader.GetBitPosition();
    Stack.Deserialize(aReader, InventoryTransfer::kMaxStackEffects);
    if (Stack.Count != 0 || !Stack.BaseId || t_readViolation)
    {
        NoteReadViolation();
        return;
    }

    Source.reset();
    Destination.reset();
    const bool cHasSource = Serialization::ReadBool(aReader);
    const bool cHasDestination = Serialization::ReadBool(aReader);
    if (cHasSource)
    {
        auto& endpoint = Source.emplace();
        endpoint.Binding.Deserialize(aReader);
        endpoint.Stack.Deserialize(aReader);
    }
    if (cHasDestination)
    {
        auto& endpoint = Destination.emplace();
        endpoint.Binding.Deserialize(aReader);
        endpoint.Stack.Deserialize(aReader);
    }
    if ((!Source && !Destination) || (Source && Destination && Source->Binding.ServerId == Destination->Binding.ServerId))
        NoteReadViolation();
    if (!t_readViolation)
        RequireCanonicalTransfer(aReader, cStart, *this);
}
