#include <Messages/InventoryTransfer.h>
#include <ReadCount.h>

#include <limits>

namespace
{
constexpr uint32_t kMaxCount = std::numeric_limits<int32_t>::max();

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

void InventoryTransfer::Identity::Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, SessionId);
    Serialization::WriteVarInt(aWriter, OperationId);
    Source.Serialize(aWriter);
    Destination.Serialize(aWriter);
}

void InventoryTransfer::Identity::Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    SessionId = ReadTransferField(aReader);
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
    Transfer.Deserialize(aReader);
    Quantity = ReadTransferField(aReader, kMaxCount);
    Stack.Deserialize(aReader, InventoryTransfer::kMaxStackEffects);
    if (Quantity == 0 || Stack.Count != 0)
        NoteReadViolation();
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
    Transfer.Deserialize(aReader);
    Result = static_cast<InventoryTransfer::Result>(
        ReadTransferField(aReader, static_cast<uint8_t>(InventoryTransfer::Result::RecoveryRequired)));
    AppliedQuantity = ReadTransferField(aReader, kMaxCount);
    const bool cHasSource = Serialization::ReadBool(aReader);
    const bool cHasDestination = Serialization::ReadBool(aReader);
    if (cHasSource)
        Source.emplace().Deserialize(aReader);
    if (cHasDestination)
        Destination.emplace().Deserialize(aReader);
    if (Result == InventoryTransfer::Result::Applied)
    {
        if (AppliedQuantity == 0 || !Source || !Destination)
            NoteReadViolation();
    }
    else if (AppliedQuantity != 0)
    {
        NoteReadViolation();
    }
}
