#pragma once

#include <Misc/IMovementState.h>
#include <cstddef>
#include <cstdint>

struct ActorState : IMovementState
{
    virtual ~ActorState();

    uint32_t flags1;
    uint32_t flags2;

    // Verified against Skyrim SE 1.7.104.0 (Ghidra static evidence: IDs 54711, 54925, 39895, 38697, 37905, 37313).
    [[nodiscard]] uint32_t GetSitSleepState() const noexcept { return (flags1 >> 14) & 0xFu; }
    [[nodiscard]] uint32_t GetFlyState() const noexcept { return (flags1 >> 18) & 0x7u; }
    [[nodiscard]] uint32_t GetKnockState() const noexcept { return (flags1 >> 25) & 0x7u; }

    [[nodiscard]] bool IsSeatedOrSleeping() const noexcept { return GetSitSleepState() != 0; }
    [[nodiscard]] bool IsFlying() const noexcept { return GetFlyState() != 0; }
    [[nodiscard]] bool IsKnockedOrRagdolled() const noexcept { return GetKnockState() != 0; }

    bool IsWeaponDrawn() const noexcept { return (flags2 >> 5 & 7) >= 3; }

    bool IsWeaponFullyDrawn() const noexcept { return (flags2 >> 5 & 7) == 3; }

    bool IsBleedingOut() const noexcept { return (flags1 & 0x1E00000) == 0x1000000 || (flags1 & 0x1E00000) == 0xE00000; }

    bool SetWeaponDrawn(bool aDraw) noexcept;
};

static_assert(offsetof(ActorState, flags1) == 0x8);
static_assert(offsetof(ActorState, flags2) == 0xC);
