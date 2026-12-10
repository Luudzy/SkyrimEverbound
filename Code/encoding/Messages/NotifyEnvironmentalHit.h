#pragma once

#include "Message.h"

#include <Structs/GameId.h>

// RQ/STAB-030: the server relays a validated root hit to the other clients that share the target's cell.
struct NotifyEnvironmentalHit final : ServerMessage
{
    static constexpr ServerOpcode Opcode = kNotifyEnvironmentalHit;

    NotifyEnvironmentalHit()
        : ServerMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const NotifyEnvironmentalHit& acRhs) const noexcept
    {
        return GetOpcode() == acRhs.GetOpcode() && Target == acRhs.Target && AttackerId == acRhs.AttackerId && Source == acRhs.Source && Projectile == acRhs.Projectile && Flags == acRhs.Flags;
    }

    GameId Target{};
    uint32_t AttackerId{}; // server id of the attacking actor
    GameId Source{};
    GameId Projectile{};
    uint8_t Flags{};
};
