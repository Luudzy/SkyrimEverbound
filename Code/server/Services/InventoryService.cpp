#include "InventoryService.h"

#include <Components.h>
#include <World.h>
#include <GameServer.h>

#include <Messages/NotifyObjectInventoryChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Messages/InventoryCorrectionApplied.h>
#include <Messages/InventoryTransfer.h>
#include <Events/UpdateEvent.h>
#include <Events/PlayerLeaveEvent.h>
#include <Protocol.h>
#include <Messages/RequestEquipmentChanges.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/DrawWeaponRequest.h>

#include <Setting.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
Console::Setting bEnableItemDrops{"Gameplay:bEnableItemDrops", "(Experimental) Syncs dropped items by players", false};

uint64_t TrySendBoundedInventorySnapshot(
    const Player& acPlayer, NotifyInventorySnapshot& aResponse, const InventoryComponent& acInventory) noexcept
{
    // Bound the work and wire size before copying the snapshot, including nested effects.
    constexpr size_t cMaxEntries = 512;
    constexpr size_t cMaxEffects = 1024;
    const auto& inventory = acInventory.GetContent();
    if (inventory.Entries.size() > cMaxEntries)
        return 0;

    size_t remainingEffects = cMaxEffects;
    for (const auto& entry : inventory.Entries)
    {
        if (entry.EnchantData.Effects.size() > remainingEffects)
            return 0;
        remainingEffects -= entry.EnchantData.Effects.size();
    }

    aResponse.Revision = std::max<uint64_t>(1, acInventory.GetRevision());
    aResponse.CurrentInventory = inventory;
    return acPlayer.Send(aResponse) ? aResponse.Revision : 0;
}

bool CanObserveTransferEndpoint(const World& acWorld, const Player& acPlayer, entt::entity aEntity) noexcept
{
    const auto* pCell = acWorld.try_get<CellIdComponent>(aEntity);
    const auto& playerCell = acPlayer.GetCellComponent();
    const auto* pCharacter = acWorld.try_get<CharacterComponent>(aEntity);
    return pCell && *pCell && playerCell && pCell->IsInRange(playerCell, pCharacter && pCharacter->IsDragon()) &&
           acWorld.IsInActorNarrativeScope(aEntity, acPlayer);
}

void RefreshTransferObservation(const World& acWorld, const Player& acPlayer, const Inventory::Entry& acStack,
                                std::optional<NotifyInventoryTransferObservation::EndpointState>& aEndpoint) noexcept
{
    if (!aEndpoint)
        return;

    const auto cEntity = static_cast<entt::entity>(aEndpoint->Binding.ServerId);
    if (acWorld.valid(cEntity) && CanObserveTransferEndpoint(acWorld, acPlayer, cEntity))
    {
        const auto* pOwner = acWorld.try_get<OwnerComponent>(cEntity);
        const auto* pInventory = acWorld.try_get<InventoryComponent>(cEntity);
        const auto* pObject = acWorld.try_get<ObjectComponent>(cEntity);
        const bool cMatches = pOwner ? pOwner->GetOwner() && pOwner->OwnershipEpoch == aEndpoint->Binding.OwnershipEpoch
                                     : aEndpoint->Binding.OwnershipEpoch == 0 && pObject && pObject->IsContainer;
        if (pInventory && cMatches)
        {
            if (const auto cCount = pInventory->CountStack(acStack))
            {
                aEndpoint->Stack = {pInventory->GetRevision(), static_cast<uint32_t>(*cCount)};
                return;
            }
        }
    }

    // A new binding obtains its inventory through ordinary replication.
    aEndpoint.reset();
}

void LogCorrectionDrop(const Player& acPlayer, const InventoryCausalOrder::PendingCorrections::Entry& acEntry,
                       InventoryCausalOrder::PendingCorrections::DropReason aReason) noexcept
{
    const char* pReason = aReason == InventoryCausalOrder::PendingCorrections::DropReason::Expired ? "expired" : "reclaimed";
    spdlog::warn("Inventory correction {} for player {} target {} epoch {} operation {} after {} admitted sends",
                 pReason, acPlayer.GetId(), acEntry.Binding.ServerId, acEntry.Binding.Epoch, acEntry.OperationId,
                 acEntry.Attempts);
}
}

InventoryService::InventoryService(World& aWorld, entt::dispatcher& aDispatcher)
    : m_world(aWorld)
{
    m_updateConnection = aDispatcher.sink<UpdateEvent>().connect<&InventoryService::OnUpdate>(this);
    m_playerLeaveConnection = aDispatcher.sink<PlayerLeaveEvent>().connect<&InventoryService::OnPlayerLeave>(this);
    m_correctionAppliedConnection = aDispatcher.sink<PacketEvent<InventoryCorrectionApplied>>().connect<&InventoryService::OnCorrectionApplied>(this);
    m_inventoryChangeConnection = aDispatcher.sink<PacketEvent<RequestInventoryChanges>>().connect<&InventoryService::OnInventoryChanges>(this);
    m_inventoryTransferConnection = aDispatcher.sink<PacketEvent<RequestInventoryTransfer>>().connect<&InventoryService::OnInventoryTransfer>(this);
    m_inventoryTransferRecoveryConnection = aDispatcher.sink<PacketEvent<RequestInventoryTransferRecovery>>().connect<&InventoryService::OnInventoryTransferRecovery>(this);
    m_inventoryTransferAppliedConnection = aDispatcher.sink<PacketEvent<InventoryTransferApplied>>().connect<&InventoryService::OnInventoryTransferApplied>(this);
    m_equipmentChangeConnection = aDispatcher.sink<PacketEvent<RequestEquipmentChanges>>().connect<&InventoryService::OnEquipmentChanges>(this);
    m_inventorySnapshotConnection = aDispatcher.sink<PacketEvent<RequestInventorySnapshot>>().connect<&InventoryService::OnInventorySnapshotRequest>(this);
    m_drawWeaponConnection = aDispatcher.sink<PacketEvent<DrawWeaponRequest>>().connect<&InventoryService::OnWeaponDrawnRequest>(this);
}

void InventoryService::OnPlayerLeave(const PlayerLeaveEvent& acEvent) noexcept
{
    auto* pPlayer = acEvent.pPlayer;
    if (!pPlayer)
        return;

    const auto& token = pPlayer->GetTransferSessionToken();
    if (!token.IsValid())
        return;

    if (const auto* pOutcome = pPlayer->GetInventoryTransfers().GetLastOutcome())
        m_transferArchive.Archive(token, pOutcome->Request, pOutcome->Response, InventoryTransferArchive::Clock::now());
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

    if (!pPlayer->TryConsumeInventorySnapshotBudget())
        return;
    NotifyInventorySnapshot response;
    response.ServerId = request.ServerId;
    response.OwnershipEpoch = request.OwnershipEpoch;
    response.Cookie = request.Cookie;
    TrySendBoundedInventorySnapshot(*pPlayer, response, *pInventory);
}

void InventoryService::OnCorrectionApplied(const PacketEvent<InventoryCorrectionApplied>& acEvent) noexcept
{
    auto* pPlayer = acEvent.GetSender();
    if (!pPlayer || !(pPlayer->GetCapabilities() & kCapCausalInventoryCorrection))
        return;
    const auto& packet = acEvent.Packet;
    const bool cUsesRevision = (pPlayer->GetCapabilities() & kCapInventoryCorrectionRevision) != 0;
    if ((packet.Revision != 0) != cUsesRevision)
        return;
    pPlayer->GetPendingInventoryCorrections().Confirm(
        {packet.ServerId, packet.OwnershipEpoch}, packet.OperationId, packet.Revision);
}

void InventoryService::OnUpdate(const UpdateEvent&) noexcept
{
    using namespace InventoryCausalOrder;
    const auto now = PendingCorrections::Clock::now();
    Vector<ConnectionId_t> expiredObservers;
    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if ((pPlayer->GetCapabilities() & kCapInventoryTransfer) &&
            !pPlayer->GetInventoryTransfers().PublishObservation(now, [this, pPlayer](const auto& acPending)
            {
                auto observation = acPending;
                // If a publication was refused, include any intervening canonical
                // mutations instead of replaying a stale delta to the observer.
                RefreshTransferObservation(m_world, *pPlayer, observation.Stack, observation.Source);
                RefreshTransferObservation(m_world, *pPlayer, observation.Stack, observation.Destination);
                return (!observation.Source && !observation.Destination) || pPlayer->Send(observation);
            }))
            expiredObservers.push_back(pPlayer->GetConnectionId());

        using Resolution = PendingCorrections::Resolution<InventoryComponent>;
        auto resolve = [this, pPlayer](Target aBinding) -> Resolution
        {
            const auto entity = static_cast<entt::entity>(aBinding.ServerId);
            if (!m_world.valid(entity))
                return Resolution::Missing();
            const auto* pInventory = m_world.try_get<InventoryComponent>(entity);
            if (!pInventory)
                return Resolution::Missing();
            const auto* pCell = m_world.try_get<CellIdComponent>(entity);
            const auto& playerCell = pPlayer->GetCellComponent();
            if (aBinding.Epoch == 0)
            {
                const auto* pObject = m_world.try_get<ObjectComponent>(entity);
                if (!pObject || !pObject->IsContainer)
                    return Resolution::Missing();
                if (playerCell && (!pCell || !*pCell || !playerCell.IsInRange(*pCell, false)))
                    return Resolution::TemporarilyUnavailable();
            }
            else
            {
                const auto* pOwner = m_world.try_get<OwnerComponent>(entity);
                const auto* pCharacter = m_world.try_get<CharacterComponent>(entity);
                if (!pOwner || pOwner->OwnershipEpoch != aBinding.Epoch || !pCharacter || pCharacter->IsPlayer())
                    return Resolution::Missing();
                if (!pOwner->GetOwner() || !m_world.IsInActorNarrativeScope(entity, *pPlayer))
                    return Resolution::TemporarilyUnavailable();
                if (pOwner->GetOwner() != pPlayer &&
                    (!pCell || !*pCell || !playerCell || !playerCell.IsInRange(*pCell, pCharacter->IsDragon())))
                    return Resolution::TemporarilyUnavailable();
                if (pOwner->GetOwner() == pPlayer && pCell && *pCell && playerCell &&
                    !playerCell.IsInRange(*pCell, pCharacter->IsDragon()))
                    return Resolution::TemporarilyUnavailable();
            }
            return Resolution::Ready(*pInventory);
        };
        pPlayer->GetPendingInventoryCorrections().Update(now, resolve,
            [pPlayer](const PendingCorrections::Entry& acEntry, const InventoryComponent& acInventory)
            {
                NotifyCausalInventoryCorrection causal;
                NotifyInventorySnapshot legacy;
                NotifyInventorySnapshot& response = acEntry.OperationId != 0 ? causal : legacy;
                causal.AckOperationId = acEntry.OperationId;
                response.ServerId = acEntry.Binding.ServerId;
                response.OwnershipEpoch = acEntry.Binding.Epoch;
                return TrySendBoundedInventorySnapshot(*pPlayer, response, acInventory);
            },
            [pPlayer](const PendingCorrections::Entry& acEntry, PendingCorrections::DropReason aReason)
            {
                LogCorrectionDrop(*pPlayer, acEntry, aReason);
            });
    }

    m_transferArchive.Prune(now);
    // Kick can synchronously remove Player objects from the manager.
    for (ConnectionId_t connection : expiredObservers)
    {
        if (const auto* pPlayer = m_world.GetPlayerManager().GetByConnectionId(connection))
        {
            spdlog::warn("Inventory observation expired for player {}; reconnect required for a fresh snapshot", pPlayer->GetId());
            GameServer::Get()->Kick(connection);
        }
    }
}

void InventoryService::OnInventoryTransferApplied(const PacketEvent<InventoryTransferApplied>& acEvent) noexcept
{
    auto* pSender = acEvent.GetSender();
    if (!pSender || !(pSender->GetCapabilities() & kCapInventoryTransfer))
        return;

    const auto& token = pSender->GetTransferSessionToken();
    if (!token.IsValid() || acEvent.Packet.Transfer.SessionId != token.SessionId)
        return;

    (void)pSender->GetInventoryTransfers().MarkApplied(acEvent.Packet.Transfer);
}

void InventoryService::OnInventoryTransferRecovery(const PacketEvent<RequestInventoryTransferRecovery>& acEvent) noexcept
{
    auto* pSender = acEvent.GetSender();
    if (!pSender || !(pSender->GetCapabilities() & kCapInventoryTransfer))
        return;

    const auto& packet = acEvent.Packet;
    const auto now = InventoryTransferArchive::Clock::now();

    // Check current live session first if the client proves possession of its active token.
    if (pSender->GetTransferSessionToken().IsValid() &&
        pSender->GetTransferSessionToken().ConstantTimeMatches(packet.OriginalSession))
    {
        if (const auto* pLive = pSender->GetInventoryTransfers().Find(packet.OriginalRequest))
        {
            pSender->Send(*pLive);
            return;
        }
    }

    // Check archived outcomes from prior sessions on this server process. Never mutates inventories.
    if (const auto* pArchived = m_transferArchive.Find(packet.OriginalSession, packet.OriginalRequest, now))
    {
        pSender->Send(*pArchived);
        return;
    }

    // Unknown, expired, server restarted, or the original request never reached the server.
    NotifyInventoryTransferResult response;
    response.Transfer = packet.OriginalRequest.Transfer;
    response.Result = InventoryTransfer::Result::RecoveryRequired;
    pSender->Send(response);
}

void InventoryService::OnInventoryTransfer(const PacketEvent<RequestInventoryTransfer>& acEvent) noexcept
{
    auto* pSender = acEvent.GetSender();
    const auto& request = acEvent.Packet;
    const auto& transfer = request.Transfer;
    if (!pSender || !(pSender->GetCapabilities() & kCapInventoryTransfer))
        return;

    const auto& token = pSender->GetTransferSessionToken();
    if (!token.IsValid() || transfer.SessionId != token.SessionId)
        return;

    NotifyInventoryTransferResult response;
    response.Transfer = transfer;
    auto& session = pSender->GetInventoryTransfers();
    if (const auto* pCached = session.Find(request))
    {
        pSender->Send(*pCached);
        return;
    }
    if (session.IsAwaitingApplication() || !pSender->RegisterOperation(transfer.OperationId))
    {
        // A stale or altered request gives no information about the original outcome.
        response.Result = InventoryTransfer::Result::RecoveryRequired;
        pSender->Send(response);
        return;
    }

    const auto cSource = static_cast<entt::entity>(transfer.Source.ServerId);
    const auto cDestination = static_cast<entt::entity>(transfer.Destination.ServerId);
    const auto cPlayer = pSender->GetCharacter();
    const bool cOwnsSource = cPlayer == cSource;
    const bool cOwnsDestination = cPlayer == cDestination;
    if (cOwnsSource != cOwnsDestination && request.Stack.BaseId && !request.Stack.IsQuestItem &&
        !request.Stack.IsWorn() && std::isfinite(request.Stack.ExtraCharge) &&
        std::isfinite(request.Stack.ExtraHealth) &&
        std::all_of(request.Stack.EnchantData.Effects.begin(), request.Stack.EnchantData.Effects.end(),
                    [](const Inventory::EffectItem& acEffect) noexcept
                    {
                        return std::isfinite(acEffect.Magnitude) && std::isfinite(acEffect.RawCost);
                    }))
    {
        const auto resolve = [this, pSender](entt::entity aEntity, uint32_t aEpoch, bool aOwn) -> InventoryComponent*
        {
            if (!m_world.valid(aEntity))
                return nullptr;

            if (aOwn)
            {
                const auto* pOwner = m_world.try_get<OwnerComponent>(aEntity);
                if (!pOwner || pOwner->GetOwner() != pSender || pOwner->OwnershipEpoch != aEpoch)
                    return nullptr;
            }
            else
            {
                const auto* pCell = m_world.try_get<CellIdComponent>(aEntity);
                const auto& playerCell = pSender->GetCellComponent();
                if (!pCell || !*pCell || !playerCell || !pCell->IsInRange(playerCell, false) ||
                    !m_world.IsInActorNarrativeScope(aEntity, *pSender))
                    return nullptr;

                if (const auto* pObject = m_world.try_get<ObjectComponent>(aEntity))
                {
                    if (aEpoch != 0 || !pObject->IsContainer || pObject->CurrentLockData.IsLocked)
                        return nullptr;
                }
                else
                {
                    const auto* pCharacter = m_world.try_get<CharacterComponent>(aEntity);
                    const auto* pOwner = m_world.try_get<OwnerComponent>(aEntity);
                    if (!pCharacter || pCharacter->IsPlayer() || !pCharacter->IsDead() ||
                        !pOwner || !pOwner->GetOwner() || pOwner->OwnershipEpoch != aEpoch)
                        return nullptr;
                }
            }

            return m_world.try_get<InventoryComponent>(aEntity);
        };

        auto* pSource = resolve(cSource, transfer.Source.OwnershipEpoch, cOwnsSource);
        auto* pDestination = resolve(cDestination, transfer.Destination.OwnershipEpoch, cOwnsDestination);
        if (pSource && pDestination)
        {
            using ObservationEndpoint = NotifyInventoryTransferObservation::EndpointState;
            struct Recipient
            {
                Player* Observer{};
                bool SeesSource{};
                bool SeesDestination{};
            };
            Vector<Recipient> recipients;
            bool canPublish = true;
            for (Player* pObserver : m_world.GetPlayerManager())
            {
                if (pObserver == pSender || !(pObserver->GetCapabilities() & kCapInventoryTransfer))
                    continue;
                const bool cSeesSource = CanObserveTransferEndpoint(m_world, *pObserver, cSource);
                const bool cSeesDestination = CanObserveTransferEndpoint(m_world, *pObserver, cDestination);
                if (!cSeesSource && !cSeesDestination)
                    continue;
                if (!pObserver->GetInventoryTransfers().HasObservationCapacity())
                {
                    canPublish = false;
                    break;
                }
                recipients.push_back({pObserver, cSeesSource, cSeesDestination});
            }

            if (canPublish)
            {
                auto stack = request.Stack;
                stack.Count = static_cast<int32_t>(request.Quantity);
                response.AppliedQuantity = static_cast<uint32_t>(pSource->TransferTo(*pDestination, stack));
                if (response.AppliedQuantity != 0)
                {
                    response.Result = InventoryTransfer::Result::Applied;
                    const auto now = InventoryTransferSession::Clock::now();
                    for (const auto& recipient : recipients)
                    {
                        NotifyInventoryTransferObservation observation;
                        observation.Stack = request.Stack;
                        if (recipient.SeesSource)
                            observation.Source = ObservationEndpoint{transfer.Source, {}};
                        if (recipient.SeesDestination)
                            observation.Destination = ObservationEndpoint{transfer.Destination, {}};
                        recipient.Observer->GetInventoryTransfers().QueueObservation(std::move(observation), now);
                    }
                    // Preserve mixed-capability observer compatibility if a peer lacks kCapInventoryTransfer.
                    for (Player* pObserver : m_world.GetPlayerManager())
                    {
                        if (pObserver == pSender || (pObserver->GetCapabilities() & kCapInventoryTransfer))
                            continue;
                        if (CanObserveTransferEndpoint(m_world, *pObserver, cSource))
                        {
                            NotifyInventoryChanges legacySrc;
                            legacySrc.ServerId = transfer.Source.ServerId;
                            legacySrc.OwnershipEpoch = transfer.Source.OwnershipEpoch;
                            legacySrc.Item = request.Stack;
                            legacySrc.Item.Count = -static_cast<int32_t>(response.AppliedQuantity);
                            pObserver->Send(legacySrc);
                        }
                        if (CanObserveTransferEndpoint(m_world, *pObserver, cDestination))
                        {
                            NotifyInventoryChanges legacyDst;
                            legacyDst.ServerId = transfer.Destination.ServerId;
                            legacyDst.OwnershipEpoch = transfer.Destination.OwnershipEpoch;
                            legacyDst.Item = request.Stack;
                            legacyDst.Item.Count = static_cast<int32_t>(response.AppliedQuantity);
                            pObserver->Send(legacyDst);
                        }
                    }
                }
            }
        }

        if (pSource)
        {
            if (const auto cCount = pSource->CountStack(request.Stack))
                response.Source = InventoryTransfer::StackState{pSource->GetRevision(), static_cast<uint32_t>(*cCount)};
        }
        if (pDestination)
        {
            if (const auto cCount = pDestination->CountStack(request.Stack))
                response.Destination = InventoryTransfer::StackState{pDestination->GetRevision(), static_cast<uint32_t>(*cCount)};
        }
    }

    // Retain the result before the first attempt to publish it. A retry only reads this result.
    session.Store(std::move(acEvent.Packet), response);
    pSender->Send(response);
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
    else if (const auto* pObjectComponent = m_world.try_get<ObjectComponent>(*it); pObjectComponent && !pObjectComponent->IsContainer)
    {
        spdlog::debug(
            "Rejected inventory change from player {:X} for non-container object {:X}",
            acMessage.pPlayer->GetId(), message.ServerId);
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
    const int32_t cRequestedCount = message.Item.Count;
    applied.Count = inventoryComponent.ApplyDelta(applied);

    // Keep the obligation across budget windows and transport sends. Any subsequently accepted operation on
    // this binding advances the ACK to the latest local operation represented by the next canonical snapshot.
    auto* pSender = acMessage.GetSender();
    if ((pSender->GetCapabilities() & kCapInventorySnapshotRecovery) != 0)
    {
        const auto* pCharacter = m_world.try_get<CharacterComponent>(*it);
        const bool cClamped = applied.Count != cRequestedCount &&
            (!pOwnerComponent || ((message.UpdateClients || isRemoteNpcInteraction) && pCharacter && !pCharacter->IsPlayer()));
        const uint64_t cAck = (pSender->GetCapabilities() & kCapCausalInventoryCorrection) != 0 ? message.OperationId : 0;
        using PendingCorrections = InventoryCausalOrder::PendingCorrections;
        const bool cTracked = pSender->GetPendingInventoryCorrections().Track(
            {message.ServerId, message.OwnershipEpoch}, cAck, cClamped, PendingCorrections::Clock::now(),
            [pSender](const PendingCorrections::Entry& acEntry, PendingCorrections::DropReason aReason)
            {
                LogCorrectionDrop(*pSender, acEntry, aReason);
            });
        if (!cTracked)
            spdlog::warn("Inventory correction queue is full for player {} target {} epoch {} operation {}",
                         pSender->GetId(), message.ServerId, message.OwnershipEpoch, cAck);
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
