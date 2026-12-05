#include <Messages/NotifyInventorySnapshot.h>
#include <ReadCount.h>

void NotifyInventorySnapshot::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Serialization::WriteVarInt(aWriter, Cookie);
    Serialization::WriteVarInt(aWriter, Revision);
    CurrentInventory.Serialize(aWriter);
}

void NotifyInventorySnapshot::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    ServerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    OwnershipEpoch = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Cookie = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Revision = Serialization::ReadVarInt(aReader);
    CurrentInventory.Deserialize(aReader);
}

void NotifyCausalInventoryCorrection::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Serialization::WriteVarInt(aWriter, ServerId);
    Serialization::WriteVarInt(aWriter, OwnershipEpoch);
    Serialization::WriteVarInt(aWriter, Revision);
    Serialization::WriteVarInt(aWriter, AckOperationId);
    CurrentInventory.Serialize(aWriter);
}

void NotifyCausalInventoryCorrection::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);
    const uint64_t cServerId = Serialization::ReadVarInt(aReader);
    const uint64_t cEpoch = Serialization::ReadVarInt(aReader);
    Revision = Serialization::ReadVarInt(aReader);
    AckOperationId = Serialization::ReadVarInt(aReader);
    if ((cServerId >> 32) || (cEpoch >> 32) || Revision == 0 || AckOperationId == 0)
    {
        NoteReadViolation();
        return;
    }
    ServerId = static_cast<uint32_t>(cServerId);
    OwnershipEpoch = static_cast<uint32_t>(cEpoch);
    CurrentInventory.Deserialize(aReader);
}
