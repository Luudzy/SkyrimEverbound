#include <Messages/EnvironmentalHitRequest.h>

void EnvironmentalHitRequest::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Target.Serialize(aWriter);
    CellId.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, AttackerId);
    Source.Serialize(aWriter);
    Projectile.Serialize(aWriter);
    aWriter.WriteBits(Flags, 8);
}

void EnvironmentalHitRequest::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ClientMessage::DeserializeRaw(aReader);

    Target.Deserialize(aReader);
    CellId.Deserialize(aReader);
    AttackerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Source.Deserialize(aReader);
    Projectile.Deserialize(aReader);
    uint64_t flags = 0;
    aReader.ReadBits(flags, 8);
    Flags = flags & 0xFF;
}
