#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Messages/CharacterSpawnRequest.h>
#include <Messages/NotifyEquipmentChanges.h>

struct WaitingFor3D
{
    WaitingFor3D(const CharacterSpawnRequest& acSpawnRequest, bool aHasFactions = true)
        : SpawnRequest(acSpawnRequest)
        , HasFactions(aHasFactions)
    {
    }

    // Spawn state is mutated on the update thread. A fresh version fences both replacement and edits.
    // Do not reset CorpseReadyWaitMs here: routine health/AV/inventory/faction deltas must not postpone
    // the bounded corpse-readiness fallback timeout (EVB-REV-BATCH-A-02 F2).
    void MarkSnapshotChanged() noexcept
    {
        SnapshotVersion = ++s_nextSnapshotVersion;
    }

    CharacterSpawnRequest SpawnRequest{};
    GameId LastKnownWorldSpaceId{};
    GameId LastKnownCellId{};
    bool HasFactions;
    uint8_t FailedCreateAttempts{0};
    double CorpseReadyWaitMs{0.0};
    uint64_t SpawnGeneration{++s_nextSnapshotVersion};
    uint64_t SnapshotVersion{SpawnGeneration};

    // Equipment changes of the current ownership epoch that arrived before the 3D was ready. SpawnRequest.InventoryContent
    // is applied wholesale (RemoveAllItems + re-add) when the 3D appears, so anything applied earlier would be wiped.
    // Inventory deltas are folded into the snapshot; equipment is replayed after it, in arrival order.
    Vector<NotifyEquipmentChanges> DeferredEquipment{};

    // Set when more distinct equipment changes than the bounded queue holds were pending: the queue was cleared and the
    // actor's equipment may be stale until an authoritative snapshot is applied.
    bool DeferredEquipmentOverflowed{false};

    // Astra C3: preserves the local player's kill credit across WaitingFor3D until KillAfter runs,
    // fenced to the ownership epoch that ruled the actor dead.
    bool CreditLocalKiller{false};
    uint32_t KillerCreditEpoch{0};

private:
    inline static uint64_t s_nextSnapshotVersion{};
};
