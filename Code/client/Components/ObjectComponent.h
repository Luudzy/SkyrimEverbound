#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include "InventorySnapshotRevision.h"

#include "InventoryBindingState.h"

struct ObjectComponent
{
    ObjectComponent(const uint32_t acId, const bool aIsContainer = false)
        : Id(acId)
        , IsContainer(aIsContainer)
    {
    }

    uint32_t Id;
    bool IsContainer{false};
    InventoryBindingState InventoryBinding;
    InventorySnapshotRevision ConvergenceRevision;
};
