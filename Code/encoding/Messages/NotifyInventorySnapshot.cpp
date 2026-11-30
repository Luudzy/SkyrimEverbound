#include <Messages/NotifyInventorySnapshot.h>
#include <TiltedCore/Serialization.hpp>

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
