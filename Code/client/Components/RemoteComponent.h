#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <ActorNativeGuard.h>
#include <Structs/Inventory.h>
#include <chrono>

#include "InventoryBindingState.h"

struct RemoteComponent
{
    RemoteComponent(uint32_t aId, uint32_t aRefId, uint32_t aOwnershipEpoch,
        ActorNativeGuard::CachedSpawnReference aCachedReference = {}) noexcept
        : Id(aId)
        , CachedRefId(aRefId)
        , CachedReference(aCachedReference)
        , OwnershipEpoch(aOwnershipEpoch)
    {
    }

    uint32_t Id;
    InventoryBindingState InventoryBinding;
    uint32_t CachedRefId;
    ActorNativeGuard::CachedSpawnReference CachedReference{};
    uint32_t OwnershipEpoch;

    // Zero means no equipment recovery is pending. A new ownership epoch supersedes this marker.
    uint32_t EquipmentRecoveryEpoch{};
    uint32_t EquipmentRecoveryCookie{};
    uint64_t EquipmentRecoveryWatermark{};
    uint8_t EquipmentRecoveryAttempts{};
    std::chrono::steady_clock::time_point EquipmentRecoveryDeadline{};
    uint64_t LastRecoveredInventoryRevision{};
};
