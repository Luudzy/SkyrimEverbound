#pragma once

#include "Message.h"

#include <Structs/GameId.h>

// RQ/STAB-030: the owner of an attacker reports the root hit it landed on a world object (not an actor).
struct EnvironmentalHitRequest final : ClientMessage
{
    static constexpr ClientOpcode Opcode = kEnvironmentalHitRequest;

    EnvironmentalHitRequest()
        : ClientMessage(Opcode)
    {
    }

    void SerializeRaw(TiltedPhoques::Buffer::Writer& aWriter) const noexcept override;
    void DeserializeRaw(TiltedPhoques::Buffer::Reader& aReader) noexcept override;

    bool operator==(const EnvironmentalHitRequest& acRhs) const noexcept
    {
        return GetOpcode() == acRhs.GetOpcode() && Target == acRhs.Target && CellId == acRhs.CellId && AttackerId == acRhs.AttackerId && Source == acRhs.Source && Projectile == acRhs.Projectile && Flags == acRhs.Flags;
    }

    GameId Target{};     // the destructible reference that was hit
    GameId CellId{};     // parent cell of the target, for relevance scoping
    uint32_t AttackerId{}; // server id of the attacking actor, owned by the sender
    GameId Source{};     // weapon, spell or other source form; zero when unknown
    GameId Projectile{}; // projectile form; zero when the hit was not projectile based
    uint8_t Flags{};     // low nibble of the native hit flags
};
