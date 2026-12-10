#include <Messages/NotifyEnvironmentalHit.h>

void NotifyEnvironmentalHit::SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept
{
    Target.Serialize(aWriter);
    Serialization::WriteVarInt(aWriter, AttackerId);
    Source.Serialize(aWriter);
    Projectile.Serialize(aWriter);
    aWriter.WriteBits(Flags, 8);
}

void NotifyEnvironmentalHit::DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept
{
    ServerMessage::DeserializeRaw(aReader);

    Target.Deserialize(aReader);
    AttackerId = Serialization::ReadVarInt(aReader) & 0xFFFFFFFF;
    Source.Deserialize(aReader);
    Projectile.Deserialize(aReader);
    uint64_t flags = 0;
    aReader.ReadBits(flags, 8);
    Flags = flags & 0xFF;
}
