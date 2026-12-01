#include "InventoryService.h"

#include <Components.h>
#include <World.h>
#include <GameServer.h>

#include <Messages/NotifyObjectInventoryChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Protocol.h>
#include <Messages/RequestEquipmentChanges.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/DrawWeaponRequest.h>

#include <Setting.h>

#include <algorithm>
#include <limits>

namespace
{
Console::Setting bEnableItemDrops{"Gameplay:bEnableItemDrops", "(Experimental) Syncs dropped items by players", false};

bool TrySendBoundedInventorySnapshot(
    Player* apPlayer, const uint32_t aServerId, const uint32_t aOwnershipEpoch, const uint32_t aCookie,
    const InventoryComponent& acInventory) noexcept
{
    if (!apPlayer || !(apPlayer->GetCapabilities() & kCapInventorySnapshotRecovery) || !apPlayer->TryConsumeInventorySnapshotBudget())
        return false;

    // Bound the work and wire size before copying the snapshot, including nested effects.
    constexpr size_t cMaxEntries = 512;
    constexpr size_t cMaxEffects = 1024;
    const auto& inventory = acInventory.GetContent();
    if (inventory.Entries.size() > cMaxEntries)
        return false;

    size_t remainingEffects = cMaxEffects;
    for (const auto& entry : inventory.Entries)
    {
        if (entry.EnchantData.Effects.size() > remainingEffects)
            return false;
        remainingEffects -= entry.EnchantData.Effects.size();
    }

    NotifyInventorySnapshot response;
    response.ServerId = aServerId;
    response.OwnershipEpoch = aOwnershipEpoch;
    response.Cookie = aCookie;
    response.Revision = std::max<uint64_t>(1, acInventory.GetRevision());
    response.CurrentInventory = inventory;
    apPlayer->Send(response);
    return true;
}
}

InventoryService::InventoryService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_inventoryChangeConnection = aDispatcher.sink<PacketEvent<RequestInventoryChanges>>().connect<&InventoryService::OnInventoryChanges>(this);
    m_equipmentChangeConnection = aDispatcher.sink<PacketEvent<RequestEquipmentChanges>>().connect<&InventoryService::OnEquipmentChanges>(this);
    m_inventorySnapshotConnection = aDispatcher.sink<PacketEvent<RequestInventorySnapshot>>().connect<&InventoryService::OnInventorySnapshotRequest>(this);
    m_drawWeaponConnection = aDispatcher.sink<PacketEvent<DrawWeaponRequest>>().connect<&InventoryService::OnWeaponDrawnRequest>(this);
}

void InventoryService::OnInventorySnapshotRequest(const PacketEvent<RequestInventorySnapshot>& acEvent) noexcept
{
    auto* pPlayer = acEvent.GetSender();
    if (!pPlayer || !(pPlayer->GetCapabilities() & kCapInventorySnapshotRecovery))
        return;

    const auto& request = acEvent.Packet;
    if (request.Cookie == 0 || request.OwnershipEpoch == 0)
        return;

    const auto entity = static_cast<entt::entity>(request.ServerId);
    if (!m_world.valid(entity))
        return;

    const auto* pCharacter = m_world.try_get<CharacterComponent>(entity);
    const auto* pOwner = m_world.try_get<OwnerComponent>(entity);
    const auto* pCell = m_world.try_get<CellIdComponent>(entity);
    const auto* pInventory = m_world.try_get<InventoryComponent>(entity);
    if (!pCharacter || !pOwner || !pOwner->GetOwner() || !pCell || !pInventory || pOwner->OwnershipEpoch != request.OwnershipEpoch)
        return;

    const auto& playerCell = pPlayer->GetCellComponent();
    if (!playerCell || !*pCell || !pCell->IsInRange(playerCell, pCharacter->IsDragon()) ||
        !m_world.IsInActorNarrativeScope(entity, *pPlayer))
        return;

    TrySendBoundedInventorySnapshot(pPlayer, request.ServerId, request.OwnershipEpoch, request.Cookie, *pInventory);
}

void InventoryService::OnInventoryChanges(const PacketEvent<RequestInventoryChanges>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto view = m_world.view<InventoryComponent>();

    const auto it = view.find(static_cast<entt::entity>(message.ServerId));

    if (it == view.end())
        return;

    bool isRemoteNpcInteraction = false;

    const auto* pOwnerComponent = m_world.try_get<OwnerComponent>(*it);
    if (pOwnerComponent)
    {
        if (!m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
            return;

        const auto* pOwner = pOwnerComponent->GetOwner();
        if (pOwnerComponent->OwnershipEpoch != message.OwnershipEpoch)
        {
            const uint32_t ownerId = pOwner ? pOwner->GetId() : 0;
            spdlog::debug(
                "Rejected inventory change from player {:X} for actor {:X} at stale epoch {}; current owner is {:X} at epoch {}",
                acMessage.pPlayer->GetId(), message.ServerId, message.OwnershipEpoch, ownerId, pOwnerComponent->OwnershipEpoch);
            return;
        }

        if (pOwner != acMessage.pPlayer)
        {
            const auto* pCharacterComponent = m_world.try_get<CharacterComponent>(*it);
            const auto* pCellComponent = m_world.try_get<CellIdComponent>(*it);
            // A non-owner may still change an NPC's inventory through normal gameplay interactions
            // such as pickpocketing or looting. The epoch and range checks keep the interaction tied
            // to the currently visible incarnation of that NPC.
            isRemoteNpcInteraction = pOwner && pCharacterComponent && pCellComponent && !pCharacterComponent->IsPlayer()
                && acMessage.pPlayer->GetCellComponent().IsInRange(*pCellComponent, pCharacterComponent->IsDragon());

            if (!isRemoteNpcInteraction)
            {
                const uint32_t ownerId = pOwner ? pOwner->GetId() : 0;
                spdlog::debug(
                    "Rejected inventory change from player {:X} for actor {:X} because it is owned by player {:X}", acMessage.pPlayer->GetId(), message.ServerId, ownerId);
                return;
            }
        }
    }
    else if (message.OwnershipEpoch != 0)
    {
        spdlog::warn(
            "Rejected inventory change from player {:X} because object {:X} unexpectedly carried ownership epoch {}",
            acMessage.pPlayer->GetId(), message.ServerId, message.OwnershipEpoch);
        return;
    }

    if (message.Item.Count == 0)
        return;

    // Idempotency: a resent or duplicated request (same OperationId from the same player) must not apply twice.
    // Checked after the authorization above so a rejected request never consumes its id.
    if (!acMessage.pPlayer->RegisterOperation(message.OperationId))
    {
        spdlog::info("Ignored duplicate inventory operation {} from player {:X} for object {:X}", message.OperationId, acMessage.pPlayer->GetId(), message.ServerId);
        return;
    }

    auto& inventoryComponent = view.get<InventoryComponent>(*it);
    auto applied = message.Item;
    // Native removal and drop take a positive int32 count, so keep its magnitude representable.
    applied.Count = std::max(applied.Count, -std::numeric_limits<int32_t>::max());
    const int32_t cRequestedCount = applied.Count;
    applied.Count = inventoryComponent.ApplyDelta(applied);

    // If the canonical quantity applied differs from what the originating client requested (insufficient stock,
    // concurrent loot clamp, unmatched removal, or saturation), send a bounded authoritative snapshot back to the
    // sender so it converges without synthesizing phantom items from deltas. Never overwrite a player's own inventory.
    if (applied.Count != cRequestedCount)
    {
        const auto* pCharacterComponent = m_world.try_get<CharacterComponent>(*it);
        const bool cCanConvergeOrigin = !pOwnerComponent ||
            ((message.UpdateClients || isRemoteNpcInteraction) && pCharacterComponent && !pCharacterComponent->IsPlayer());
        if (cCanConvergeOrigin)
        {
            TrySendBoundedInventorySnapshot(
                acMessage.GetSender(), message.ServerId, message.OwnershipEpoch, 0, inventoryComponent);
        }
    }

    if (applied.Count == 0 || (!message.UpdateClients && !isRemoteNpcInteraction))
        return;

    NotifyInventoryChanges notify;
    notify.ServerId = message.ServerId;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.Item = std::move(applied);

    notify.Drop = bEnableItemDrops && !isRemoteNpcInteraction ? message.Drop : false;

    const entt::entity cOrigin = static_cast<entt::entity>(message.ServerId);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cOrigin, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void InventoryService::OnEquipmentChanges(const PacketEvent<RequestEquipmentChanges>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto view = m_world.view<InventoryComponent, CharacterComponent, OwnerComponent>();

    const auto it = view.find(static_cast<entt::entity>(message.ServerId));

    if (it == view.end())
        return;

    const auto& owner = view.get<OwnerComponent>(*it);
    if (owner.GetOwner() != acMessage.pPlayer || owner.OwnershipEpoch != message.OwnershipEpoch ||
        !m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
    {
        const uint32_t ownerId = owner.GetOwner() ? owner.GetOwner()->GetId() : 0;
        spdlog::debug(
            "Rejected equipment change from player {:X} for actor {:X}; current owner is {:X} at epoch {}, requested epoch {}",
            acMessage.pPlayer->GetId(), message.ServerId, ownerId, owner.OwnershipEpoch, message.OwnershipEpoch);
        return;
    }

    auto& inventoryComponent = view.get<InventoryComponent>(*it);
    inventoryComponent.ApplyEquipment(message.CurrentInventory);

    NotifyEquipmentChanges notify;
    notify.ServerId = message.ServerId;
    notify.OwnershipEpoch = message.OwnershipEpoch;
    notify.ItemId = message.ItemId;
    notify.EquipSlotId = message.EquipSlotId;
    notify.Count = message.Count;
    notify.Unequip = message.Unequip;
    notify.IsSpell = message.IsSpell;
    notify.IsShout = message.IsShout;

    const entt::entity cOrigin = static_cast<entt::entity>(message.ServerId);
    if (!GameServer::Get()->SendToPlayersInRange(notify, cOrigin, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void InventoryService::OnWeaponDrawnRequest(const PacketEvent<DrawWeaponRequest>& acMessage) noexcept
{
    auto& message = acMessage.Packet;

    auto characterView = m_world.view<CharacterComponent, OwnerComponent>();
    const auto it = characterView.find(static_cast<entt::entity>(message.Id));

    if (it != std::end(characterView) && characterView.get<OwnerComponent>(*it).GetOwner() == acMessage.pPlayer &&
        m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
    {
        // Persistent state: a request from an earlier ownership epoch must not overwrite the state of the current one.
        // A v3 peer (negotiated kCapOwnershipEpochEvents) MUST send the epoch; omitting it is rejected. A legacy peer is
        // accepted on the owner check alone (explicit compatibility policy), but an epoch it does send is still validated.
        const uint32_t currentEpoch = characterView.get<OwnerComponent>(*it).OwnershipEpoch;
        const bool epochRequired = (acMessage.pPlayer->GetCapabilities() & kCapOwnershipEpochEvents) != 0;
        if (epochRequired && !message.HasOwnershipEpoch)
        {
            spdlog::warn("Rejected weapon drawn update for actor {:x}: missing ownership epoch from a v3 peer", message.Id);
            return;
        }
        if (message.HasOwnershipEpoch && message.OwnershipEpoch == 0)
        {
            spdlog::warn("Rejected weapon drawn update for actor {:x}: invalid ownership epoch 0", message.Id);
            return;
        }
        if (message.HasOwnershipEpoch && message.OwnershipEpoch != currentEpoch)
        {
            spdlog::debug("Rejected weapon drawn update for actor {:x} at stale epoch {} (current {})", message.Id, message.OwnershipEpoch, currentEpoch);
            return;
        }

        auto& characterComponent = characterView.get<CharacterComponent>(*it);
        characterComponent.SetWeaponDrawn(message.IsWeaponDrawn);
        spdlog::debug("Updating weapon drawn state {:x}:{}", message.Id, message.IsWeaponDrawn);
    }
}
