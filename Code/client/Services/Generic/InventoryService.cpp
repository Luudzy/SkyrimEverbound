#include <Services/InventoryService.h>

#include <Messages/RequestObjectInventoryChanges.h>
#include <Messages/NotifyObjectInventoryChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Protocol.h>
#include <Messages/RequestEquipmentChanges.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/DrawWeaponRequest.h>
#include <Messages/NotifyDrawWeapon.h>

#include <Events/UpdateEvent.h>
#include <Events/InventoryChangeEvent.h>
#include <Events/EquipmentChangeEvent.h>

#include <World.h>
#include <EngineBridge/ActorBindingTracker.h>
#include <Games/Skyrim/Interface/UI.h>
#include <PlayerCharacter.h>
#include <Forms/TESObjectCELL.h>
#include <Actor.h>
#include <Structs/ObjectData.h>
#include <Forms/TESWorldSpace.h>
#include <Games/TES.h>
#include <Games/Overrides.h>
#include <EquipManager.h>
#include <Games/ActorExtension.h>
#include <Forms/TESNPC.h>
#include <DefaultObjectManager.h>
#include <DeferredEquipmentQueue.h>

InventoryService::InventoryService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_snapshotConnection = m_dispatcher.sink<NotifyInventorySnapshot>().connect<&InventoryService::OnInventorySnapshot>(this);
    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&InventoryService::OnUpdate>(this);
    m_inventoryConnection = m_dispatcher.sink<InventoryChangeEvent>().connect<&InventoryService::OnInventoryChangeEvent>(this);
    m_equipmentConnection = m_dispatcher.sink<EquipmentChangeEvent>().connect<&InventoryService::OnEquipmentChangeEvent>(this);
    m_inventoryChangeConnection = m_dispatcher.sink<NotifyInventoryChanges>().connect<&InventoryService::OnNotifyInventoryChanges>(this);
    m_equipmentChangeConnection = m_dispatcher.sink<NotifyEquipmentChanges>().connect<&InventoryService::OnNotifyEquipmentChanges>(this);
}

void InventoryService::OnUpdate(const UpdateEvent& acUpdateEvent) noexcept
{
    RunWeaponStateUpdates();
    RunEquipmentRecovery();
}

void InventoryService::RunEquipmentRecovery() noexcept
{
    if (!m_transport.IsOnline() || !(m_transport.GetCapabilities() & kCapInventorySnapshotRecovery))
        return;

    const auto now = std::chrono::steady_clock::now();
    if (now < m_nextRecoveryRequest)
        return;

    auto view = m_world.view<RemoteComponent, FormIdComponent>(entt::exclude<LocalComponent, WaitingFor3D>);
    for (auto entity : view)
    {
        auto& remote = view.get<RemoteComponent>(entity);
        if (!remote.EquipmentRecoveryEpoch || remote.EquipmentRecoveryEpoch != remote.OwnershipEpoch ||
            remote.EquipmentRecoveryAttempts >= 3 || now < remote.EquipmentRecoveryDeadline)
            continue;

        auto* pActor = Cast<Actor>(TESForm::GetById(view.get<FormIdComponent>(entity).Id));
        if (!pActor || !pActor->GetNiNode())
            continue;

        RequestInventorySnapshot request;
        request.ServerId = remote.Id;
        request.OwnershipEpoch = remote.OwnershipEpoch;
        request.Cookie = m_nextRecoveryCookie++;
        if (request.Cookie == 0)
            request.Cookie = m_nextRecoveryCookie++;

        ++remote.EquipmentRecoveryAttempts;
        remote.EquipmentRecoveryDeadline = now + std::chrono::seconds(3);
        m_nextRecoveryRequest = now + std::chrono::milliseconds(1250);
        remote.EquipmentRecoveryCookie = m_transport.Send(request) ? request.Cookie : 0;
        return;
    }
}

void InventoryService::OnInventorySnapshot(const NotifyInventorySnapshot& acMessage) noexcept
{
    if (!m_transport.IsOnline() || !(m_transport.GetCapabilities() & kCapInventorySnapshotRecovery) || acMessage.Revision == 0)
        return;

    // Branch A: solicited equipment/inventory recovery (Cookie != 0) for a RemoteComponent actor.
    if (acMessage.Cookie != 0)
    {
        auto view = m_world.view<RemoteComponent, FormIdComponent>(entt::exclude<LocalComponent, WaitingFor3D>);
        for (auto entity : view)
        {
            auto& remote = view.get<RemoteComponent>(entity);
            if (remote.Id != acMessage.ServerId || remote.OwnershipEpoch != acMessage.OwnershipEpoch ||
                remote.EquipmentRecoveryEpoch != acMessage.OwnershipEpoch || remote.EquipmentRecoveryCookie != acMessage.Cookie ||
                std::chrono::steady_clock::now() >= remote.EquipmentRecoveryDeadline ||
                acMessage.Revision <= remote.LastRecoveredInventoryRevision)
                continue;

            auto* pActor = Cast<Actor>(TESForm::GetById(view.get<FormIdComponent>(entity).Id));
            if (!pActor || !pActor->GetNiNode())
                return;

            remote.EquipmentRecoveryCookie = 0;
            const uint32_t formId = view.get<FormIdComponent>(entity).Id;
            pActor->SetActorInventory(acMessage.CurrentInventory);

            if (!m_world.valid(entity) || m_world.any_of<LocalComponent, WaitingFor3D>(entity))
                return;

            auto* pRemote = m_world.try_get<RemoteComponent>(entity);
            pActor = Cast<Actor>(TESForm::GetById(formId));
            const auto* pForm = m_world.try_get<FormIdComponent>(entity);
            if (!pRemote || !pActor || !pForm || pForm->Id != formId || pRemote->Id != acMessage.ServerId ||
                pRemote->OwnershipEpoch != acMessage.OwnershipEpoch || pRemote->EquipmentRecoveryEpoch != acMessage.OwnershipEpoch)
                return;

            pRemote->LastRecoveredInventoryRevision = acMessage.Revision;
            if (pActor->GetActorInventory().MatchesSnapshot(acMessage.CurrentInventory))
            {
                pRemote->EquipmentRecoveryEpoch = 0;
                pRemote->EquipmentRecoveryAttempts = 0;
            }
            else
            {
                spdlog::warn("[Deferred] inventory recovery did not converge for actor {:X} at revision {}", acMessage.ServerId, acMessage.Revision);
            }
            return;
        }
        return;
    }

    // Branch B: unsolicited authoritative divergence convergence (Cookie == 0) pushed when this client's
    // requested delta differed from the server's applied quantity (insufficient stock, concurrent loot, unmatched removal).
    if (acMessage.OwnershipEpoch != 0)
    {
        auto remoteView = m_world.view<RemoteComponent>(entt::exclude<LocalComponent>);
        for (auto entity : remoteView)
        {
            auto& remote = remoteView.get<RemoteComponent>(entity);
            if (remote.Id != acMessage.ServerId || remote.OwnershipEpoch != acMessage.OwnershipEpoch)
                continue;

            if (acMessage.Revision < remote.LastRecoveredInventoryRevision)
                return;

            if (auto* pWaiting = m_world.try_get<WaitingFor3D>(entity))
            {
                // Authoritative snapshot supersedes earlier queued equipment deltas; drop them so old
                // deltas cannot replay over the newer snapshot when 3D finishes loading.
                pWaiting->SpawnRequest.InventoryContent = acMessage.CurrentInventory;
                pWaiting->MarkSnapshotChanged();
                pWaiting->DeferredEquipment.clear();
                pWaiting->DeferredEquipmentOverflowed = false;
                remote.EquipmentRecoveryEpoch = 0;
                remote.EquipmentRecoveryCookie = 0;
                remote.EquipmentRecoveryAttempts = 0;
                remote.EquipmentRecoveryDeadline = {};
                remote.LastRecoveredInventoryRevision = acMessage.Revision;
                return;
            }

            const auto* pForm = m_world.try_get<FormIdComponent>(entity);
            Actor* pActor = pForm ? Cast<Actor>(TESForm::GetById(pForm->Id)) : nullptr;
            if (!pActor || !pActor->GetNiNode() || !pActor->GetExtension() || pActor->GetExtension()->IsPlayer())
                return;

            const uint32_t formId = pForm->Id;
            if (!pActor->GetActorInventory().MatchesSnapshot(acMessage.CurrentInventory))
                pActor->SetActorInventory(acMessage.CurrentInventory);

            if (!m_world.valid(entity))
                return;
            auto* pRemotePost = m_world.try_get<RemoteComponent>(entity);
            const auto* pFormPost = m_world.try_get<FormIdComponent>(entity);
            if (pRemotePost && pFormPost && pFormPost->Id == formId && pRemotePost->Id == acMessage.ServerId &&
                pRemotePost->OwnershipEpoch == acMessage.OwnershipEpoch)
            {
                pRemotePost->LastRecoveredInventoryRevision = acMessage.Revision;
            }
            return;
        }

        auto localView = m_world.view<LocalComponent, FormIdComponent>();
        for (auto entity : localView)
        {
            const auto& local = localView.get<LocalComponent>(entity);
            if (local.Id != acMessage.ServerId || local.OwnershipEpoch != acMessage.OwnershipEpoch)
                continue;

            if (!local.ConvergenceRevision.Accepts(acMessage.Revision))
                return;

            const uint32_t formId = localView.get<FormIdComponent>(entity).Id;
            Actor* pActor = Cast<Actor>(TESForm::GetById(formId));
            if (!pActor || !pActor->GetNiNode() || !pActor->GetExtension() || pActor->GetExtension()->IsPlayer())
                return;

            const bool cReconcile = !pActor->GetActorInventory().MatchesSnapshot(acMessage.CurrentInventory);
            if (cReconcile)
            {
                // Suppress local EquipHook/UnEquipHook echoes during authoritative snapshot reconciliation.
                pActor->GetExtension()->SetRemote(true);
                pActor->SetActorInventory(acMessage.CurrentInventory);
            }

            if (!m_world.valid(entity))
                return;
            auto* pLocalPost = m_world.try_get<LocalComponent>(entity);
            const auto* pFormPost = m_world.try_get<FormIdComponent>(entity);
            if (!pLocalPost || !pFormPost || pFormPost->Id != formId || pLocalPost->Id != acMessage.ServerId ||
                pLocalPost->OwnershipEpoch != acMessage.OwnershipEpoch)
                return;

            if (cReconcile)
            {
                Actor* pPostActor = Cast<Actor>(TESForm::GetById(formId));
                if (pPostActor && pPostActor->GetExtension())
                    pPostActor->GetExtension()->SetRemote(false);
            }
            pLocalPost->ConvergenceRevision.Record(acMessage.Revision);
            return;
        }
        return;
    }

    // Shared non-actor container (OwnershipEpoch == 0).
    const auto entity = Utils::FindEntityByServerId(acMessage.ServerId);
    if (!entity)
        return;

    const auto* pBinding = m_world.try_get<ObjectComponent>(*entity);
    const auto* pForm = m_world.try_get<FormIdComponent>(*entity);
    if (!pBinding || !pForm || !pBinding->ConvergenceRevision.Accepts(acMessage.Revision))
        return;

    const uint32_t cFormId = pForm->Id;
    auto* pObject = Cast<TESObjectREFR>(TESForm::GetById(cFormId));
    if (!pObject || Cast<Actor>(pObject))
        return;

    Inventory current = pObject->GetInventory();
    if (!current.MatchesSnapshot(acMessage.CurrentInventory))
    {
        ScopedInventoryOverride _;
        if (current.ContainsQuestItems())
            pObject->SetInventoryRetainingQuestItems(current, acMessage.CurrentInventory);
        else
            pObject->SetInventory(acMessage.CurrentInventory);
    }
    if (!m_world.valid(*entity))
        return;
    auto* pBindingPost = m_world.try_get<ObjectComponent>(*entity);
    const auto* pFormPost = m_world.try_get<FormIdComponent>(*entity);
    if (pBindingPost && pFormPost && pFormPost->Id == cFormId && pBindingPost->Id == acMessage.ServerId)
        pBindingPost->ConvergenceRevision.Record(acMessage.Revision);
}

void InventoryService::OnInventoryChangeEvent(const InventoryChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();

    const auto iter = std::find_if(std::begin(view), std::end(view), [view, formId = acEvent.FormId](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (iter == std::end(view))
        return;

    uint32_t serverId = 0;
    if (acEvent.OwnershipEpoch != 0)
    {
        const auto* pLocalComponent = m_world.try_get<LocalComponent>(*iter);
        const auto* pRemoteComponent = m_world.try_get<RemoteComponent>(*iter);
        const bool ownershipMatches = (pLocalComponent && pLocalComponent->Id == acEvent.ServerId && pLocalComponent->OwnershipEpoch == acEvent.OwnershipEpoch)
            || (pRemoteComponent && pRemoteComponent->Id == acEvent.ServerId && pRemoteComponent->OwnershipEpoch == acEvent.OwnershipEpoch);

        if (!ownershipMatches)
        {
            spdlog::debug("Discarded an inventory change for actor {:X} because ownership changed after it was queued (epoch {})", acEvent.ServerId, acEvent.OwnershipEpoch);
            return;
        }

        serverId = acEvent.ServerId;
    }
    else
    {
        if (Cast<Actor>(TESForm::GetById(acEvent.FormId)))
            return;

        const std::optional<uint32_t> serverIdRes = Utils::GetServerId(*iter);
        if (!serverIdRes)
        {
            spdlog::warn(
                "Discarded inventory change for form {:X} because it has no server entity (item {:X}, count {})", acEvent.FormId, acEvent.Item.BaseId.BaseId, acEvent.Item.Count);
            return;
        }
        serverId = *serverIdRes;
    }

    RequestInventoryChanges request;
    request.ServerId = serverId;
    request.OwnershipEpoch = acEvent.OwnershipEpoch;
    request.Item = acEvent.Item;
    request.Drop = acEvent.Drop;
    request.UpdateClients = acEvent.UpdateClients;
    request.OperationId = m_nextOperationId++;

    m_transport.Send(request);

    spdlog::info("Sending item request, item: {:X}, count: {}, target object: {:X}", acEvent.Item.BaseId.BaseId, acEvent.Item.Count, acEvent.FormId);
}

void InventoryService::OnEquipmentChangeEvent(const EquipmentChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();

    const auto iter = std::find_if(std::begin(view), std::end(view), [view, formId = acEvent.ActorId](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (iter == std::end(view))
        return;

    const auto* pLocalComponent = m_world.try_get<LocalComponent>(*iter);
    if (acEvent.OwnershipEpoch == 0 || !pLocalComponent || pLocalComponent->Id != acEvent.ServerId || pLocalComponent->OwnershipEpoch != acEvent.OwnershipEpoch)
    {
        spdlog::debug("Discarded an equipment change for actor {:X} because ownership changed after it was queued (epoch {})", acEvent.ServerId, acEvent.OwnershipEpoch);
        return;
    }

    Actor* pActor = Cast<Actor>(TESForm::GetById(acEvent.ActorId));
    if (!pActor)
        return;

    auto& modSystem = World::Get().GetModSystem();

    RequestEquipmentChanges request;
    request.ServerId = acEvent.ServerId;
    request.OwnershipEpoch = acEvent.OwnershipEpoch;

    if (!modSystem.GetServerModId(acEvent.EquipSlotId, request.EquipSlotId))
        return;
    if (!modSystem.GetServerModId(acEvent.ItemId, request.ItemId))
        return;

    request.Count = acEvent.Count;
    request.Unequip = acEvent.Unequip;
    request.IsSpell = acEvent.IsSpell;
    request.IsShout = acEvent.IsShout;
    request.IsAmmo = acEvent.IsAmmo;
    request.CurrentInventory = pActor->GetEquipment();

    m_transport.Send(request);

    spdlog::info("Sending equipment request, item: {:X}, count: {}, target object: {:X}", acEvent.ItemId, acEvent.Count, acEvent.ActorId);
}

void InventoryService::OnNotifyInventoryChanges(const NotifyInventoryChanges& acMessage) noexcept
{
    if (acMessage.OwnershipEpoch != 0)
    {
        entt::entity actorEntity = entt::null;

        auto remoteView = m_world.view<RemoteComponent>(entt::exclude<LocalComponent>);
        const auto remoteIt = std::find_if(remoteView.begin(), remoteView.end(), [remoteView, &acMessage](const entt::entity aEntity)
        {
            const auto& remoteComponent = remoteView.get<RemoteComponent>(aEntity);
            return remoteComponent.Id == acMessage.ServerId && remoteComponent.OwnershipEpoch == acMessage.OwnershipEpoch;
        });

        if (remoteIt != remoteView.end())
        {
            actorEntity = *remoteIt;
        }
        else
        {
            auto localView = m_world.view<LocalComponent>();
            const auto localIt = std::find_if(localView.begin(), localView.end(), [localView, &acMessage](const entt::entity aEntity)
            {
                const auto& localComponent = localView.get<LocalComponent>(aEntity);
                return localComponent.Id == acMessage.ServerId && localComponent.OwnershipEpoch == acMessage.OwnershipEpoch;
            });

            if (localIt != localView.end())
            {
                actorEntity = *localIt;
            }
        }

        if (actorEntity == entt::null)
        {
            spdlog::debug("Discarded an inventory update for actor {:X} because epoch {} is no longer current", acMessage.ServerId, acMessage.OwnershipEpoch);
            return;
        }

        // The 3D is not ready: SetActorInventory will replace the inventory with the spawn snapshot, which would
        // wipe this change. Fold it into the snapshot instead of touching the actor.
        if (auto* pWaiting = m_world.try_get<WaitingFor3D>(actorEntity))
        {
            pWaiting->SpawnRequest.InventoryContent.AddOrRemoveEntry(acMessage.Item);
            pWaiting->MarkSnapshotChanged();
            spdlog::info("[Deferred] inventory change for actor {:X} folded into the pending spawn snapshot (epoch {})", acMessage.ServerId, acMessage.OwnershipEpoch);
            return;
        }

        const auto* pFormId = m_world.try_get<FormIdComponent>(actorEntity);
        if (!pFormId)
            return;

        Actor* pActor = Cast<Actor>(TESForm::GetById(pFormId->Id));
        if (!pActor)
            return;

        ScopedInventoryOverride _;

        if (acMessage.Drop)
        {
            if (pActor->parentCell && pActor->GetNiNode())
                pActor->DropOrPickUpObject(acMessage.Item, nullptr, nullptr);
            else
                pActor->AddOrRemoveItem(acMessage.Item);
        }
        else
            pActor->AddOrRemoveItem(acMessage.Item);

        return;
    }

    TESObjectREFR* pObject = Utils::GetByServerId<TESObjectREFR>(acMessage.ServerId);
    if (!pObject)
        return;

    ScopedInventoryOverride _;
    pObject->AddOrRemoveItem(acMessage.Item);
}

void InventoryService::OnNotifyEquipmentChanges(const NotifyEquipmentChanges& acMessage) noexcept
{
    auto view = m_world.view<RemoteComponent>(entt::exclude<LocalComponent>);
    const auto it = std::find_if(view.begin(), view.end(), [view, &acMessage](const entt::entity aEntity)
    {
        const auto& remoteComponent = view.get<RemoteComponent>(aEntity);
        return remoteComponent.Id == acMessage.ServerId && remoteComponent.OwnershipEpoch == acMessage.OwnershipEpoch;
    });
    if (it == view.end())
    {
        spdlog::debug("Discarded an equipment update for actor {:X} because epoch {} is no longer current", acMessage.ServerId, acMessage.OwnershipEpoch);
        return;
    }

    if (auto* pWaiting = m_world.try_get<WaitingFor3D>(*it))
    {
        // Equipping before the 3D exists is lost when the spawn snapshot is applied; replay it afterwards.
        // Equipment is persistent state: a later change of the same item/slot replaces the earlier one (coalescing), so only
        // more than 64 DISTINCT pending changes overflow. Then the queue is cleared, never trimmed silently, and the actor is
        // flagged so the loss is logged at replay time and an authoritative snapshot is needed (protocol v4 item).
        if (pWaiting->DeferredEquipmentOverflowed)
            return;

        constexpr size_t cMaxDistinctDeferredEquipment = 64;
        const auto pushResult = DeferredEquipmentQueue::Push(pWaiting->DeferredEquipment, acMessage, cMaxDistinctDeferredEquipment);
        if (pushResult == DeferredEquipmentQueue::PushResult::Overflow)
        {
            pWaiting->DeferredEquipmentOverflowed = true;
            auto& remote = view.get<RemoteComponent>(*it);
            if (remote.EquipmentRecoveryEpoch != acMessage.OwnershipEpoch)
            {
                remote.EquipmentRecoveryEpoch = acMessage.OwnershipEpoch;
                remote.EquipmentRecoveryCookie = 0;
                remote.EquipmentRecoveryAttempts = 0;
                remote.EquipmentRecoveryDeadline = {};
            }
            spdlog::error("[Deferred] equipment queue for actor {:X} overflowed ({} distinct changes): cleared, an authoritative resync is required", acMessage.ServerId, cMaxDistinctDeferredEquipment);
            return;
        }
        spdlog::info("[Deferred] equipment change for actor {:X} queued until its 3D is ready (epoch {}, queued {})", acMessage.ServerId, acMessage.OwnershipEpoch, pWaiting->DeferredEquipment.size());
        return;
    }

    const auto* pFormId = m_world.try_get<FormIdComponent>(*it);
    if (!pFormId)
        return;

    const uint32_t cFormId = pFormId->Id;
    const uint32_t cServerId = acMessage.ServerId;
    const uint32_t cEpoch = acMessage.OwnershipEpoch;

    auto& modSystem = World::Get().GetModSystem();

    const uint32_t cItemId = modSystem.GetGameId(acMessage.ItemId);
    if (cItemId == 0 || !TESForm::GetById(cItemId))
    {
        spdlog::error("Could not find inventory item {:X}:{:X}", acMessage.ItemId.ModId, acMessage.ItemId.BaseId);
        return;
    }

    const uint32_t cEquipSlotId = modSystem.GetGameId(acMessage.EquipSlotId);
    auto* pEquipManager = EquipManager::Get();
    if (!pEquipManager)
        return;

    const uint32_t cGen = m_world.GetActorBindings().GetGeneration(cServerId);
    m_world.GetActorBindings().ExecuteRemoteOperation(
        cServerId, cEpoch, ActorBindings::Operation::SetInventory, Lifecycle::Operation::SetInventory,
        [this, &acMessage, cFormId, cServerId, cEpoch, cGen, cItemId, cEquipSlotId, pEquipManager](Actor* apActor)
        {
            TESForm* pItem = TESForm::GetById(cItemId);
            if (!pItem)
                return;

            TESForm* pEquipSlot = cEquipSlotId != 0 ? TESForm::GetById(cEquipSlotId) : nullptr;
            uint32_t slotId = 0;
            if (pEquipSlot == DefaultObjectManager::Get().rightEquipSlot)
                slotId = 1;

            if (acMessage.IsSpell)
            {
                if (acMessage.Unequip)
                    pEquipManager->UnEquipSpell(apActor, pItem, slotId);
                else
                    pEquipManager->EquipSpell(apActor, pItem, slotId);

                return;
            }
            if (acMessage.IsShout)
            {
                if (acMessage.Unequip)
                    pEquipManager->UnEquipShout(apActor, pItem);
                else
                    pEquipManager->EquipShout(apActor, pItem);

                return;
            }

            // TODO: ExtraData necessary? probably
            const bool cIsWeaponOrAmmo = pItem->formType == FormType::Weapon || pItem->formType == FormType::Ammo;
            const int32_t cApplyCount = (!acMessage.Unequip && pItem->formType != FormType::Ammo && acMessage.Count <= 0) ? 1 : acMessage.Count;
            if (acMessage.Unequip)
            {
                pEquipManager->UnEquip(apActor, pItem, nullptr, cApplyCount, pEquipSlot, false, true, false, cIsWeaponOrAmmo, nullptr);
                return;
            }

            // Unequip all armor first, since the game won't auto unequip armor. Re-resolve Actor* and check
            // binding generation across each potentially reentrant UnEquip/Equip call.
            auto& localModSystem = World::Get().GetModSystem();
            Inventory wornArmor{};
            if (pItem->formType == FormType::Armor)
            {
                wornArmor = apActor->GetWornArmor();
                for (const auto& armor : wornArmor.Entries)
                {
                    if (!m_world.GetActorBindings().IsBindingCurrent(cServerId, cEpoch, cGen))
                        return;
                    Actor* pCurActor = Cast<Actor>(TESForm::GetById(cFormId));
                    if (!pCurActor)
                        return;
                    const uint32_t cArmorId = localModSystem.GetGameId(armor.BaseId);
                    TESForm* pArmor = cArmorId != 0 ? TESForm::GetById(cArmorId) : nullptr;
                    if (pArmor)
                        pEquipManager->UnEquip(pCurActor, pArmor, nullptr, 1, pEquipSlot, false, true, false, false, nullptr);
                }
            }

            if (!m_world.GetActorBindings().IsBindingCurrent(cServerId, cEpoch, cGen))
                return;
            Actor* pEquipActor = Cast<Actor>(TESForm::GetById(cFormId));
            pItem = TESForm::GetById(cItemId);
            if (!pEquipActor || !pItem)
                return;

            const bool cIsWeapon = pItem->formType == FormType::Weapon;
            const bool cWasWeaponDrawn = pEquipActor->actorState.IsWeaponDrawn();
            pEquipManager->Equip(pEquipActor, pItem, nullptr, cApplyCount, pEquipSlot, false, true, false, cIsWeaponOrAmmo);

            if (cIsWeapon && cWasWeaponDrawn && m_world.GetActorBindings().IsBindingCurrent(cServerId, cEpoch, cGen))
            {
                if (Actor* pPostWeaponActor = Cast<Actor>(TESForm::GetById(cFormId));
                    pPostWeaponActor && !pPostWeaponActor->IsDead())
                    pPostWeaponActor->SetWeaponDrawnEx(true);
            }

            for (const auto& armor : wornArmor.Entries)
            {
                if (!m_world.GetActorBindings().IsBindingCurrent(cServerId, cEpoch, cGen))
                    return;
                Actor* pCurActor = Cast<Actor>(TESForm::GetById(cFormId));
                if (!pCurActor)
                    return;
                const uint32_t cArmorId = localModSystem.GetGameId(armor.BaseId);
                TESForm* pArmor = cArmorId != 0 ? TESForm::GetById(cArmorId) : nullptr;
                if (pArmor)
                    pEquipManager->Equip(pCurActor, pArmor, nullptr, 1, pEquipSlot, false, true, false, false);
            }
        });
}

void InventoryService::RunWeaponStateUpdates() noexcept
{
    if (!m_transport.IsConnected())
        return;

    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenUpdates = 500ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenUpdates)
        return;

    lastSendTimePoint = now;

    auto view = m_world.view<FormIdComponent, LocalComponent>();

    for (auto entity : view)
    {
        const auto& formIdComponent = view.get<FormIdComponent>(entity);
        Actor* const pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor)
            continue;

        auto& localComponent = view.get<LocalComponent>(entity);

        bool isWeaponDrawn = pActor->actorState.IsWeaponDrawn();
        if (isWeaponDrawn != localComponent.IsWeaponDrawn)
        {
            localComponent.IsWeaponDrawn = isWeaponDrawn;

            DrawWeaponRequest request;
            request.Id = localComponent.Id;
            request.IsWeaponDrawn = isWeaponDrawn;
            request.OwnershipEpoch = localComponent.OwnershipEpoch;

            m_transport.Send(request);
        }
    }
}
