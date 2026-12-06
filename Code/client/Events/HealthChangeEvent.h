#pragma once

struct TESObjectREFR;

/**
 * @brief Dispatched when a local or remote actor's health changes locally.
 *
 * The exact hueristics for what hit is registered by who can be found in
 * the Actor::HookDamageActor() hook.
 */
struct HealthChangeEvent
{
    HealthChangeEvent(uint32_t aHitteeId, float aDeltaHealth, bool aFlooredLethalHit = false)
        : HitteeId(aHitteeId)
        , DeltaHealth(aDeltaHealth)
        , FlooredLethalHit(aFlooredLethalHit)
    {
    }

    uint32_t HitteeId;
    float DeltaHealth;
    // The local player's lethal hit on a living remote copy was floored (AUD-CMB-01); the owner decides the death.
    bool FlooredLethalHit;
};
