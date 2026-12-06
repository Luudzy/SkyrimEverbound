#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/ActorValues.h>

#include <chrono>

struct ActorValuesComponent
{
    ActorValues CurrentActorValues{};
    // AUD-CMB-02: when health last changed, and whether the settled value was re-sent since.
    std::chrono::steady_clock::time_point LastHealthChange{};
    bool HealthSettled{true};
};
