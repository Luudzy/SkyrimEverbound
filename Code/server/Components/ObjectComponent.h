#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/LockData.h>
#include <Game/Player.h>
#include <cstdint>

struct ObjectComponent
{
    explicit ObjectComponent(const uint32_t aLastSenderId = 0, const bool aIsContainer = false) noexcept
        : LastSenderId(aLastSenderId)
        , IsContainer(aIsContainer)
    {
    }

    uint32_t LastSenderId{0};
    LockData CurrentLockData{};
    bool IsContainer{false};
};
