#include <Services/InventoryService.h>

#include <Messages/RequestObjectInventoryChanges.h>
#include <Messages/NotifyObjectInventoryChanges.h>
#include <Messages/RequestInventoryChanges.h>
#include <Messages/NotifyInventoryChanges.h>
#include <Messages/RequestInventorySnapshot.h>
#include <Messages/NotifyInventorySnapshot.h>
#include <Protocol.h>
#include <Messages/InventoryCorrectionApplied.h>
#include <Messages/InventoryTransfer.h>
#include <Services/InventoryMutation.h>
#include <InventoryCausalOrder.h>
#include <InventoryTransferReconcile.h>
#include <Messages/RequestEquipmentChanges.h>
#include <Messages/NotifyEquipmentChanges.h>
#include <Messages/DrawWeaponRequest.h>
#include <Messages/NotifyDrawWeapon.h>

#include <Events/UpdateEvent.h>
#include <Events/ConnectedEvent.h>
#include <Events/InventoryChangeEvent.h>
#include <Events/InventoryTransferEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/EquipmentChangeEvent.h>

#include <World.h>
#include <ActorNativeGuard.h>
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

void InventoryMutation::Queue(Tracker::Capture& aCapture, RunnerService& aRunner, uint64_t aSession, InventoryChangeEvent aEvent) noexcept
{
    g_tracker.Begin(aCapture, aSession, std::move(aEvent), [&aRunner, aSession](InventoryChangeEvent aCaptured)
    {
        return aRunner.TriggerForSession(aSession, std::move(aCaptured));
    });
}

void InventoryMutation::QueueTransfer(Tracker::Capture& aSrcCapture, Tracker::Capture& aDstCapture, RunnerService& aRunner, uint64_t aSession, InventoryTransferEvent aEvent) noexcept
{
    g_tracker.BeginTransfer(aSrcCapture, aDstCapture, aSession, std::move(aEvent), [&aRunner, aSession](InventoryTransferEvent aCaptured)
    {
        return aRunner.TriggerForSession(aSession, std::move(aCaptured));
    });
}

namespace
{
constexpr size_t kMaxRetainedObservations = 64;
constexpr auto kTransferRetryInterval = std::chrono::seconds(3);
constexpr uint8_t kMaxRecoveryAttempts = 5;

int64_t CountExactNativeStack(TESObjectREFR* apRef, const Inventory::Entry& acStack) noexcept
{
    if (!apRef)
        return 0;
    const uint32_t cBaseFormId = World::Get().GetModSystem().GetGameId(acStack.BaseId);
    if (cBaseFormId == 0)
        return 0;
    const Inventory cInv = apRef->GetInventory([cBaseFormId](TESForm& aForm) { return aForm.formID == cBaseFormId; });
    int64_t total = 0;
    for (const auto& entry : cInv.Entries)
    {
        if (entry.Count > 0 && entry.CanBeMerged(acStack))
            total += entry.Count;
    }
    return total;
}

void ApplyExactStackDelta(TESObjectREFR* apRef, const Inventory::Entry& acStack, int32_t aDelta) noexcept
{
    if (!apRef || aDelta == 0)
        return;
    Inventory::Entry change = acStack;
    change.Count = aDelta;
    ScopedInventoryOverride _;
    apRef->AddOrRemoveItem(change);
}
} // namespace

InventoryService::InventoryService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_snapshotConnection = m_dispatcher.sink<NotifyInventorySnapshot>().connect<&InventoryService::OnInventorySnapshot>(this);
    m_causalCorrectionConnection = m_dispatcher.sink<NotifyCausalInventoryCorrection>().connect<&InventoryService::OnCausalInventoryCorrection>(this);
    m_transferResultConnection = m_dispatcher.sink<NotifyInventoryTransferResult>().connect<&InventoryService::OnNotifyInventoryTransferResult>(this);
    m_transferObservationConnection = m_dispatcher.sink<NotifyInventoryTransferObservation>().connect<&InventoryService::OnNotifyInventoryTransferObservation>(this);
    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&InventoryService::OnUpdate>(this);
    m_inventoryConnection = m_dispatcher.sink<InventoryChangeEvent>().connect<&InventoryService::OnInventoryChangeEvent>(this);
    m_inventoryTransferConnection = m_dispatcher.sink<InventoryTransferEvent>().connect<&InventoryService::OnInventoryTransferEvent>(this);
    m_equipmentConnection = m_dispatcher.sink<EquipmentChangeEvent>().connect<&InventoryService::OnEquipmentChangeEvent>(this);
    m_inventoryChangeConnection = m_dispatcher.sink<NotifyInventoryChanges>().connect<&InventoryService::OnNotifyInventoryChanges>(this);
    m_equipmentChangeConnection = m_dispatcher.sink<NotifyEquipmentChanges>().connect<&InventoryService::OnNotifyEquipmentChanges>(this);
    m_connectedConnection = m_dispatcher.sink<ConnectedEvent>().connect<&InventoryService::OnConnected>(this);
    m_disconnectedConnection = m_dispatcher.sink<DisconnectedEvent>().connect<&InventoryService::OnDisconnected>(this);
}

void InventoryService::OnUpdate(const UpdateEvent& acUpdateEvent) noexcept
{
    RunWeaponStateUpdates();
    FlushInventoryOutbox();
    RunEquipmentRecovery();

    ReportFenceStats();
}

void InventoryService::ReportFenceStats() noexcept
{
    const auto cNow = std::chrono::steady_clock::now();
    if (cNow < m_nextFenceReport)
        return;
    m_nextFenceReport = cNow + std::chrono::seconds(1);

    const auto cStats = InventoryMutation::g_tracker.GetFenceStats();
    const bool cNewTimeouts = cStats.Timeouts != m_reportedFenceTimeouts;
    if (cNewTimeouts)
    {
        spdlog::warn("{} inventory edit(s) stopped waiting for a correction of the same form; that correction is not acknowledged and is retried",
                     cStats.Timeouts - m_reportedFenceTimeouts);
        m_reportedFenceTimeouts = cStats.Timeouts;
    }
    // Runtime evidence for the update-thread cost of the fence: hold time on the update thread, wait time on producers.
    const bool cActivity = cStats.Holds != m_reportedFenceHolds || cStats.Waits != m_reportedFenceWaits;
    if (cActivity && (cNewTimeouts || cNow >= m_nextFenceSummary))
    {
        m_nextFenceSummary = cNow + std::chrono::seconds(30);
        m_reportedFenceHolds = cStats.Holds;
        m_reportedFenceWaits = cStats.Waits;
        spdlog::info("Inventory fence: {} holds (max {} us, p99 <= {} us, total {} us), {} producer waits (max {} us, p99 <= {} us, total {} us), {} timeouts",
                     cStats.Holds, cStats.MaxHoldUs, cStats.P99HoldUs, cStats.TotalHoldUs, cStats.Waits, cStats.MaxWaitUs, cStats.P99WaitUs, cStats.TotalWaitUs,
                     cStats.Timeouts);
    }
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

        const uint32_t cFormId = view.get<FormIdComponent>(entity).Id;
        const uint64_t cWatermark = std::max(remote.InventoryBinding.CreatedAt, remote.InventoryBinding.LastSentOperation);
        if (remote.InventoryBinding.HasUnsentOperations() ||
            !InventoryMutation::g_tracker.Covers(m_world.GetRunner().CaptureSession(), cFormId, cWatermark, remote.InventoryBinding.CreatedAt))
            continue;
        auto* pActor = Cast<Actor>(TESForm::GetById(cFormId));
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
        remote.EquipmentRecoveryWatermark = cWatermark;
        return;
    }
}

void InventoryService::OnInventorySnapshot(const NotifyInventorySnapshot& acMessage) noexcept
{
    if (!m_transport.IsOnline() || !(m_transport.GetCapabilities() & kCapInventorySnapshotRecovery) || acMessage.Revision == 0)
        return;

    if (acMessage.Cookie == 0 && (m_transport.GetCapabilities() & kCapCausalInventoryCorrection))
        return;
    const uint64_t cSession = m_world.GetRunner().CaptureSession();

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

            const uint32_t formId = view.get<FormIdComponent>(entity).Id;
            // Requests the server has not admitted yet would be overwritten by its snapshot and then applied again.
            if (!pActor->GetExtension() || pActor->GetExtension()->IsPlayer() || remote.InventoryBinding.HasUnsentOperations())
                return;
            // Same serialization as causal corrections: no local edit of this actor between the check and the replacement.
            auto fence = InventoryMutation::g_tracker.TryFence(cSession, formId, remote.EquipmentRecoveryWatermark, remote.InventoryBinding.CreatedAt);
            if (!fence)
                return;
            remote.EquipmentRecoveryCookie = 0;
            const uint64_t cBinding = remote.InventoryBinding.CreatedAt;
            Actor* const pOriginalActor = pActor;
            const Inventory cBefore = pActor->GetActorInventory();
            if (cBefore.ContainsQuestItems() && !Inventory::CanReproduceSnapshot(acMessage.CurrentInventory, cBefore))
            {
                // SetActorInventory keeps this actor's quest stacks and drops every other stack of their bases, so it
                // would lose ordinary items of those bases that the snapshot holds. Decline instead of losing items.
                spdlog::warn("[Deferred] inventory recovery for actor {:X} at revision {} declined: the snapshot holds ordinary stacks of a base kept here as a quest item",
                             acMessage.ServerId, acMessage.Revision);
                return;
            }
            pActor->SetActorInventory(acMessage.CurrentInventory);

            if (!m_world.valid(entity) || m_world.any_of<LocalComponent, WaitingFor3D>(entity))
                return;

            auto* pRemote = m_world.try_get<RemoteComponent>(entity);
            pActor = Cast<Actor>(TESForm::GetById(formId));
            const auto* pForm = m_world.try_get<FormIdComponent>(entity);
            if (!pRemote || pActor != pOriginalActor || !pForm || pForm->Id != formId || pRemote->Id != acMessage.ServerId ||
                pRemote->OwnershipEpoch != acMessage.OwnershipEpoch || pRemote->EquipmentRecoveryEpoch != acMessage.OwnershipEpoch ||
                pRemote->InventoryBinding.CreatedAt != cBinding || m_world.GetRunner().CaptureSession() != cSession ||
                !InventoryMutation::g_tracker.Covers(cSession, formId, pRemote->EquipmentRecoveryWatermark, cBinding) ||
                fence.Breached())
                return;

            pRemote->LastRecoveredInventoryRevision = acMessage.Revision;
            const Inventory cAfter = pActor->GetActorInventory();
            // Re-check the fence after the final read, as the causal path does.
            if (!fence.Breached() && cAfter.MatchesReplaceableSnapshot(acMessage.CurrentInventory, cBefore))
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
                ScopedInventoryCorrectionOverride override;
                pActor->SetActorInventory(acMessage.CurrentInventory);
            }

            if (!m_world.valid(entity))
                return;
            auto* pLocalPost = m_world.try_get<LocalComponent>(entity);
            const auto* pFormPost = m_world.try_get<FormIdComponent>(entity);
            if (!pLocalPost || !pFormPost || pFormPost->Id != formId || pLocalPost->Id != acMessage.ServerId ||
                pLocalPost->OwnershipEpoch != acMessage.OwnershipEpoch)
                return;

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

void InventoryService::OnCausalInventoryCorrection(const NotifyCausalInventoryCorrection& acMessage) noexcept
{
    if (!m_transport.IsOnline() || !(m_transport.GetCapabilities() & kCapCausalInventoryCorrection))
        return;

    const auto entity = Utils::FindEntityByServerId(acMessage.ServerId);
    if (!entity || m_world.any_of<WaitingFor3D>(*entity))
        return;

    const auto binding = [&]() -> InventoryBindingState*
    {
        if (!m_world.valid(*entity) || m_world.any_of<WaitingFor3D>(*entity))
            return nullptr;
        if (acMessage.OwnershipEpoch == 0)
        {
            auto* pObject = m_world.try_get<ObjectComponent>(*entity);
            return pObject && pObject->Id == acMessage.ServerId &&
                pObject->ConvergenceRevision.Accepts(acMessage.Revision) ? &pObject->InventoryBinding : nullptr;
        }
        if (auto* pLocal = m_world.try_get<LocalComponent>(*entity))
            return pLocal->Id == acMessage.ServerId && pLocal->OwnershipEpoch == acMessage.OwnershipEpoch &&
                pLocal->ConvergenceRevision.Accepts(acMessage.Revision) ? &pLocal->InventoryBinding : nullptr;
        auto* pRemote = m_world.try_get<RemoteComponent>(*entity);
        return pRemote && pRemote->Id == acMessage.ServerId && pRemote->OwnershipEpoch == acMessage.OwnershipEpoch &&
            acMessage.Revision >= pRemote->LastRecoveredInventoryRevision ? &pRemote->InventoryBinding : nullptr;
    };
    const auto acknowledge = [&]
    {
        InventoryCorrectionApplied receipt;
        receipt.ServerId = acMessage.ServerId;
        receipt.OwnershipEpoch = acMessage.OwnershipEpoch;
        receipt.OperationId = acMessage.AckOperationId;
        if (m_transport.GetCapabilities() & kCapInventoryCorrectionRevision)
            receipt.Revision = acMessage.Revision;
        m_transport.Send(receipt);
    };

    const auto* pBinding = binding();
    const auto* pForm = m_world.try_get<FormIdComponent>(*entity);
    if (!pBinding || !pForm)
        return;
    if (pBinding->LastAppliedCorrection == acMessage.AckOperationId &&
        pBinding->LastAppliedCorrectionRevision == acMessage.Revision)
    {
        acknowledge();
        return;
    }
    if (!pBinding->CanApply(acMessage.AckOperationId))
        return;

    const uint64_t cSession = m_world.GetRunner().CaptureSession();
    const uint64_t cBinding = pBinding->CreatedAt;
    const uint32_t cFormId = pForm->Id;
    const auto covered = [&]
    {
        return InventoryMutation::g_tracker.Covers(cSession, cFormId, acMessage.AckOperationId, cBinding);
    };

    auto* pReference = Cast<TESObjectREFR>(TESForm::GetById(cFormId));
    if (!pReference)
        return;
    Actor* pActor = Cast<Actor>(pReference);
    if ((acMessage.OwnershipEpoch != 0) != (pActor != nullptr) ||
        (pActor && (!pActor->GetNiNode() || !pActor->GetExtension() || pActor->GetExtension()->IsPlayer())))
        return;

    // Serialize the coverage check, the native replacement and the receipt decision with local edits of this form.
    // Without the fence, an off-update-thread edit could land after the check and be overwritten by the replacement.
    // A failed fence means a local edit is in flight or unsent: decline, the server retries.
    auto fence = InventoryMutation::g_tracker.TryFence(cSession, cFormId, acMessage.AckOperationId, cBinding);
    if (!fence)
        return;

    const auto readInventory = [&] { return pActor ? pActor->GetActorInventory() : pReference->GetInventory(); };
    const auto stillBound = [&]() -> InventoryBindingState*
    {
        if (!m_transport.IsOnline() || m_world.GetRunner().CaptureSession() != cSession || !m_world.valid(*entity) ||
            TESForm::GetById(cFormId) != pReference)
            return nullptr;
        auto* pCurrent = binding();
        const auto* pCurrentForm = m_world.try_get<FormIdComponent>(*entity);
        return pCurrent && pCurrent->CreatedAt == cBinding && pCurrent->CanApply(acMessage.AckOperationId) &&
            pCurrentForm && pCurrentForm->Id == cFormId ? pCurrent : nullptr;
    };
    auto current = readInventory();
    // Native replacement keeps protected quest stacks (non-player actors and objects alike) and cannot recreate quest
    // flags, so convergence is judged on what the replacement can produce (Inventory::MatchesReplaceableSnapshot).
    // Otherwise a differing quest stack fails every receipt and each retry replaces the ordinary items again.
    const Inventory cBefore = current;
    const bool cRetainsQuestItems = cBefore.ContainsQuestItems();
    const auto converged = [&](const Inventory& acNative) { return acNative.MatchesReplaceableSnapshot(acMessage.CurrentInventory, cBefore); };
    if (!converged(current))
    {
        if (!stillBound() || !covered())
            return;
        if (cRetainsQuestItems && !Inventory::CanReproduceSnapshot(acMessage.CurrentInventory, cBefore))
        {
            // The replacement would drop ordinary stacks of a base kept here as a quest item. Decline: no receipt, the
            // server retries and then expires the correction with a log, and no item is lost on this client.
            spdlog::warn("Declined inventory correction {} for form {:X}: it holds ordinary stacks of a base kept here as a quest item",
                         acMessage.AckOperationId, cFormId);
            return;
        }
        ScopedInventoryCorrectionOverride correction;
        ScopedInventoryOverride inventory;
        if (pActor)
            pActor->SetActorInventory(acMessage.CurrentInventory);
        else if (cRetainsQuestItems)
            pReference->SetInventoryRetainingQuestItems(current, acMessage.CurrentInventory);
        else
            pReference->SetInventory(acMessage.CurrentInventory);
    }

    if (!stillBound() || !covered() || fence.Breached())
        return;
    if (!converged(readInventory()))
    {
        spdlog::warn("Inventory correction {} for form {:X} did not converge after native application; not acknowledged", acMessage.AckOperationId, cFormId);
        return;
    }
    auto* pCurrent = stillBound();
    if (!pCurrent || !covered() || fence.Breached())
        return;
    pCurrent->LastAppliedCorrection = acMessage.AckOperationId;
    pCurrent->LastAppliedCorrectionRevision = acMessage.Revision;
    if (auto* pRemote = m_world.try_get<RemoteComponent>(*entity))
        pRemote->LastRecoveredInventoryRevision = acMessage.Revision;
    else if (auto* pLocal = m_world.try_get<LocalComponent>(*entity))
        pLocal->ConvergenceRevision.Record(acMessage.Revision);
    else if (auto* pObject = m_world.try_get<ObjectComponent>(*entity))
        pObject->ConvergenceRevision.Record(acMessage.Revision);
    acknowledge();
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
    InventoryBindingState* pBinding = nullptr;
    if (acEvent.OwnershipEpoch != 0)
    {
        auto* pLocalComponent = m_world.try_get<LocalComponent>(*iter);
        auto* pRemoteComponent = m_world.try_get<RemoteComponent>(*iter);
        const bool ownershipMatches = (pLocalComponent && pLocalComponent->Id == acEvent.ServerId && pLocalComponent->OwnershipEpoch == acEvent.OwnershipEpoch)
            || (pRemoteComponent && pRemoteComponent->Id == acEvent.ServerId && pRemoteComponent->OwnershipEpoch == acEvent.OwnershipEpoch);

        if (!ownershipMatches)
        {
            spdlog::debug("Discarded an inventory change for actor {:X} because ownership changed after it was queued (epoch {})", acEvent.ServerId, acEvent.OwnershipEpoch);
            return;
        }

        serverId = acEvent.ServerId;
        pBinding = pLocalComponent ? &pLocalComponent->InventoryBinding : &pRemoteComponent->InventoryBinding;
    }
    else
    {
        if (Cast<Actor>(TESForm::GetById(acEvent.FormId)))
            return;

        auto* pObject = m_world.try_get<ObjectComponent>(*iter);
        if (!pObject)
        {
            spdlog::warn(
                "Discarded inventory change for form {:X} because it has no server entity (item {:X}, count {})", acEvent.FormId, acEvent.Item.BaseId.BaseId, acEvent.Item.Count);
            return;
        }
        serverId = pObject->Id;
        pBinding = &pObject->InventoryBinding;
    }

    switch (InventoryCausalOrder::AdmitLocalChange(acEvent.OperationId, pBinding->CreatedAt))
    {
    case InventoryCausalOrder::ChangeAdmission::Send: break;
    case InventoryCausalOrder::ChangeAdmission::Stale:
        spdlog::debug("Discarded inventory change {} for form {:X}: captured before binding {}", acEvent.OperationId, acEvent.FormId, pBinding->CreatedAt);
        return;
    case InventoryCausalOrder::ChangeAdmission::Unstamped:
        spdlog::error("Dropped an unstamped inventory change for form {:X} (item {:X}, count {}): its producer bypassed InventoryMutation",
                      acEvent.FormId, acEvent.Item.BaseId.BaseId, acEvent.Item.Count);
        return;
    }

    RequestInventoryChanges request;
    request.ServerId = serverId;
    request.OwnershipEpoch = acEvent.OwnershipEpoch;
    request.Item = acEvent.Item;
    request.Drop = acEvent.Drop;
    request.UpdateClients = acEvent.UpdateClients;
    request.OperationId = acEvent.OperationId;

    // F3 / ADR-0017: unified causal outbox preserves OperationId order across single-leg and paired transfers.
    const QueuedInventoryBinding cQueued{*iter, serverId, acEvent.OwnershipEpoch, pBinding->CreatedAt};
    QueuedInventoryItem item{};
    item.IsTransfer = false;
    item.Change = std::move(request);
    if (m_inventoryOutbox.Enqueue(std::move(item), cQueued) == InventoryOutbox::Submission::Overflow)
    {
        pBinding->SendFailed = true;
        spdlog::error("Lost inventory request {} for form {:X} (item {:X}, count {}): {} requests already wait for the transport; corrections for this binding stay off until it is recreated",
                      acEvent.OperationId, acEvent.FormId, acEvent.Item.BaseId.BaseId, acEvent.Item.Count, m_inventoryOutbox.Size());
        return;
    }
    ++pBinding->QueuedOperations;
    FlushInventoryOutbox();
}

void InventoryService::OnInventoryTransferEvent(const InventoryTransferEvent& acEvent) noexcept
{
    if (!m_transport.IsOnline() || acEvent.Quantity == 0)
        return;

    const auto& sessionToken = m_transport.GetTransferSessionToken();
    if (!(m_transport.GetCapabilities() & kCapInventoryTransfer) || !sessionToken.IsValid())
        return;

    auto findEntityByForm = [this](uint32_t aFormId) -> entt::entity
    {
        auto view = m_world.view<FormIdComponent>();
        for (auto entity : view)
        {
            if (view.get<FormIdComponent>(entity).Id == aFormId)
                return entity;
        }
        return entt::null;
    };

    const uint32_t cPlayerFormId = acEvent.IsWithdraw ? acEvent.DestFormId : acEvent.SourceFormId;
    const uint32_t cPlayerServerId = acEvent.IsWithdraw ? acEvent.DestServerId : acEvent.SourceServerId;
    const uint32_t cPlayerEpoch = acEvent.IsWithdraw ? acEvent.DestEpoch : acEvent.SourceEpoch;
    const uint32_t cSharedFormId = acEvent.IsWithdraw ? acEvent.SourceFormId : acEvent.DestFormId;
    uint32_t sharedServerId = acEvent.IsWithdraw ? acEvent.SourceServerId : acEvent.DestServerId;
    const uint32_t cSharedEpoch = acEvent.IsWithdraw ? acEvent.SourceEpoch : acEvent.DestEpoch;

    const auto compensateDiscardedTransfer = [&]() noexcept
    {
        ApplyPlayerDeltaCompensation(
            acEvent.Stack,
            InventoryTransferReconcile::ComputePlayerCompensationDelta(acEvent.Quantity, 0, acEvent.IsWithdraw));
    };

    const entt::entity cPlayerEntity = findEntityByForm(cPlayerFormId);
    auto* pPlayerLocal = cPlayerEntity != entt::null ? m_world.try_get<LocalComponent>(cPlayerEntity) : nullptr;
    if (!pPlayerLocal || cPlayerEpoch == 0 || pPlayerLocal->Id != cPlayerServerId || pPlayerLocal->OwnershipEpoch != cPlayerEpoch)
    {
        spdlog::debug("Discarded paired inventory transfer {} because local player binding changed; compensating local delta", acEvent.OperationId);
        compensateDiscardedTransfer();
        return;
    }

    if (InventoryCausalOrder::AdmitLocalChange(acEvent.OperationId, pPlayerLocal->InventoryBinding.CreatedAt) !=
        InventoryCausalOrder::ChangeAdmission::Send)
    {
        compensateDiscardedTransfer();
        return;
    }

    // Resolve the shared endpoint (synced container or dead NPC).
    const entt::entity cSharedEntity = findEntityByForm(cSharedFormId);
    InventoryBindingState* pSharedBinding = nullptr;
    uint64_t sharedNativeInstanceId = 0;
    if (cSharedEpoch == 0)
    {
        auto* pObject = cSharedEntity != entt::null ? m_world.try_get<ObjectComponent>(cSharedEntity) : nullptr;
        if (!pObject)
        {
            // Unsynced container (e.g. player home or excluded quest stash): fall back cleanly to
            // a single-leg player inventory update so the player's own inventory remains synced.
            RequestInventoryChanges fallback{};
            fallback.ServerId = cPlayerServerId;
            fallback.OwnershipEpoch = cPlayerEpoch;
            fallback.Item = acEvent.Stack;
            fallback.Item.Count = acEvent.IsWithdraw ? static_cast<int32_t>(acEvent.Quantity)
                                                     : -static_cast<int32_t>(acEvent.Quantity);
            fallback.Drop = false;
            fallback.UpdateClients = true;
            fallback.OperationId = acEvent.OperationId;

            QueuedInventoryItem item{};
            item.IsTransfer = false;
            item.Change = std::move(fallback);
            const QueuedInventoryBinding cPlayerQueued{cPlayerEntity, cPlayerServerId, cPlayerEpoch, pPlayerLocal->InventoryBinding.CreatedAt};
            if (m_inventoryOutbox.Enqueue(std::move(item), cPlayerQueued) == InventoryOutbox::Submission::Overflow)
            {
                pPlayerLocal->InventoryBinding.SendFailed = true;
                compensateDiscardedTransfer();
                return;
            }
            ++pPlayerLocal->InventoryBinding.QueuedOperations;
            FlushInventoryOutbox();
            return;
        }
        if (!pObject->IsContainer)
        {
            spdlog::warn("Rejected paired inventory transfer {} targeting non-container object {:X}; compensating local delta", acEvent.OperationId, cSharedFormId);
            compensateDiscardedTransfer();
            return;
        }
        sharedServerId = pObject->Id;
        pSharedBinding = &pObject->InventoryBinding;
    }
    else
    {
        auto* pSharedLocal = cSharedEntity != entt::null ? m_world.try_get<LocalComponent>(cSharedEntity) : nullptr;
        auto* pSharedRemote = cSharedEntity != entt::null ? m_world.try_get<RemoteComponent>(cSharedEntity) : nullptr;
        if (pSharedLocal && pSharedLocal->Id == sharedServerId && pSharedLocal->OwnershipEpoch == cSharedEpoch)
        {
            pSharedBinding = &pSharedLocal->InventoryBinding;
        }
        else if (pSharedRemote && pSharedRemote->Id == sharedServerId && pSharedRemote->OwnershipEpoch == cSharedEpoch)
        {
            pSharedBinding = &pSharedRemote->InventoryBinding;
            sharedNativeInstanceId = pSharedRemote->CachedReference.InstanceId;
        }
        else
        {
            spdlog::debug("Discarded paired inventory transfer {} for corpse {:X}: ownership changed; compensating local delta", acEvent.OperationId, cSharedFormId);
            compensateDiscardedTransfer();
            return;
        }
    }

    if (InventoryCausalOrder::AdmitLocalChange(acEvent.OperationId, pSharedBinding->CreatedAt) !=
        InventoryCausalOrder::ChangeAdmission::Send)
    {
        compensateDiscardedTransfer();
        return;
    }

    QueuedTransferData transferData{};
    transferData.SessionToken = sessionToken;
    transferData.SourceFormId = acEvent.SourceFormId;
    transferData.DestFormId = acEvent.DestFormId;
    transferData.CapturedQuantity = acEvent.Quantity;
    transferData.IsWithdraw = acEvent.IsWithdraw;
    transferData.SharedBinding = QueuedInventoryBinding{cSharedEntity, sharedServerId, cSharedEpoch, pSharedBinding->CreatedAt};
    transferData.SharedNativeInstanceId = sharedNativeInstanceId;

    transferData.Request.Transfer.SessionId = sessionToken.SessionId;
    transferData.Request.Transfer.OperationId = acEvent.OperationId;
    if (acEvent.IsWithdraw)
    {
        transferData.Request.Transfer.Source = {sharedServerId, cSharedEpoch};
        transferData.Request.Transfer.Destination = {cPlayerServerId, cPlayerEpoch};
    }
    else
    {
        transferData.Request.Transfer.Source = {cPlayerServerId, cPlayerEpoch};
        transferData.Request.Transfer.Destination = {sharedServerId, cSharedEpoch};
    }
    transferData.Request.Stack = acEvent.Stack;
    transferData.Request.Stack.Count = 0;
    transferData.Request.Quantity = acEvent.Quantity;

    QueuedInventoryItem item{};
    item.IsTransfer = true;
    item.Transfer = std::move(transferData);
    const QueuedInventoryBinding cPlayerQueued{cPlayerEntity, cPlayerServerId, cPlayerEpoch, pPlayerLocal->InventoryBinding.CreatedAt};
    if (m_inventoryOutbox.Enqueue(std::move(item), cPlayerQueued) == InventoryOutbox::Submission::Overflow)
    {
        pPlayerLocal->InventoryBinding.SendFailed = true;
        pSharedBinding->SendFailed = true;
        ApplyPlayerDeltaCompensation(
            acEvent.Stack,
            InventoryTransferReconcile::ComputePlayerCompensationDelta(acEvent.Quantity, 0, acEvent.IsWithdraw));
        spdlog::error("Lost paired inventory transfer {} (item {:X}, qty {}): outbox overflow; reversed local player delta",
                      acEvent.OperationId, acEvent.Stack.BaseId.BaseId, acEvent.Quantity);
        return;
    }
    ++pPlayerLocal->InventoryBinding.QueuedOperations;
    ++pSharedBinding->QueuedOperations;
    FlushInventoryOutbox();
}

InventoryBindingState* InventoryService::ResolveQueuedBinding(const QueuedInventoryBinding& acQueued) noexcept
{
    if (!m_world.valid(acQueued.Entity))
        return nullptr;

    InventoryBindingState* pBinding = nullptr;
    if (acQueued.OwnershipEpoch != 0)
    {
        auto* pLocal = m_world.try_get<LocalComponent>(acQueued.Entity);
        auto* pRemote = m_world.try_get<RemoteComponent>(acQueued.Entity);
        if (pLocal && pLocal->Id == acQueued.ServerId && pLocal->OwnershipEpoch == acQueued.OwnershipEpoch)
            pBinding = &pLocal->InventoryBinding;
        else if (pRemote && pRemote->Id == acQueued.ServerId && pRemote->OwnershipEpoch == acQueued.OwnershipEpoch)
            pBinding = &pRemote->InventoryBinding;
    }
    else if (auto* pObject = m_world.try_get<ObjectComponent>(acQueued.Entity); pObject && pObject->Id == acQueued.ServerId)
    {
        pBinding = &pObject->InventoryBinding;
    }
    return pBinding && pBinding->CreatedAt == acQueued.CreatedAt ? pBinding : nullptr;
}

bool InventoryService::HasPendingLocalMutationForEndpoint(uint32_t aServerId, uint32_t aOwnershipEpoch, uint32_t aFormId) const noexcept
{
    if (m_activeTransfer)
    {
        const auto& shared = m_activeTransfer->Data.SharedBinding;
        if (shared.ServerId == aServerId && shared.OwnershipEpoch == aOwnershipEpoch)
            return true;
    }
    for (const auto& entry : m_inventoryOutbox.Entries())
    {
        if (entry.Request.IsTransfer)
        {
            const auto& shared = entry.Request.Transfer.SharedBinding;
            if (shared.ServerId == aServerId && shared.OwnershipEpoch == aOwnershipEpoch)
                return true;
        }
        else if (entry.Binding.ServerId == aServerId && entry.Binding.OwnershipEpoch == aOwnershipEpoch)
        {
            return true;
        }
    }
    (void)aFormId;
    return false;
}

int64_t InventoryService::ComputePendingSharedDelta(uint32_t aSharedFormId, const Inventory::Entry& acStack) const noexcept
{
    int64_t delta = 0;
    for (const auto& entry : m_inventoryOutbox.Entries())
    {
        if (entry.Request.IsTransfer)
        {
            const auto& t = entry.Request.Transfer;
            if (!t.Request.Stack.CanBeMerged(acStack))
                continue;
            if (t.SourceFormId == aSharedFormId)
                delta -= static_cast<int64_t>(t.CapturedQuantity);
            else if (t.DestFormId == aSharedFormId)
                delta += static_cast<int64_t>(t.CapturedQuantity);
        }
        else if (m_world.valid(entry.Binding.Entity))
        {
            const auto* pForm = m_world.try_get<FormIdComponent>(entry.Binding.Entity);
            if (pForm && pForm->Id == aSharedFormId && entry.Request.Change.Item.CanBeMerged(acStack))
                delta += static_cast<int64_t>(entry.Request.Change.Item.Count);
        }
    }
    return delta;
}

void InventoryService::ApplyPlayerDeltaCompensation(const Inventory::Entry& acStack, int32_t aDelta) noexcept
{
    if (aDelta == 0)
        return;
    PlayerCharacter* pPlayer = PlayerCharacter::Get();
    if (!pPlayer)
        return;
    spdlog::info("ADR-0017 player delta compensation: item {:X}:{:X} delta {}",
                 acStack.BaseId.ModId, acStack.BaseId.BaseId, aDelta);
    ApplyExactStackDelta(pPlayer, acStack, aDelta);
}

void InventoryService::QueueNewSessionPlayerSync(
    const Inventory::Entry& acStack, int32_t aDelta, uint64_t aReservedOperationId) noexcept
{
    if (!InventoryTransferReconcile::ShouldSyncPlayerCompensationToNewSession(true, aDelta))
        return;
    constexpr size_t kMaxPendingPlayerSync = 16;
    if (m_pendingNewSessionPlayerSync.size() >= kMaxPendingPlayerSync)
        m_pendingNewSessionPlayerSync.pop_front();
    PendingNewSessionPlayerSync sync{};
    sync.Stack = acStack;
    sync.Delta = aDelta;
    sync.OperationId = aReservedOperationId != 0 ? aReservedOperationId : InventoryMutation::NextStamp();
    m_pendingNewSessionPlayerSync.push_back(std::move(sync));
}

void InventoryService::ReverseLocalSharedEndpointDelta(const QueuedTransferData& acData) noexcept
{
    if (!ResolveQueuedBinding(acData.SharedBinding))
        return;
    const uint32_t cSharedFormId = acData.IsWithdraw ? acData.SourceFormId : acData.DestFormId;
    const uint32_t cClamped = std::min<uint32_t>(
        acData.CapturedQuantity, static_cast<uint32_t>(std::numeric_limits<int32_t>::max()));
    const int32_t cReverseDelta = acData.IsWithdraw ? static_cast<int32_t>(cClamped) : -static_cast<int32_t>(cClamped);
    if (cReverseDelta == 0)
        return;

    if (acData.SharedBinding.OwnershipEpoch == 0)
    {
        auto* pObject = m_world.try_get<ObjectComponent>(acData.SharedBinding.Entity);
        auto* pRef = Cast<TESObjectREFR>(TESForm::GetById(cSharedFormId));
        if (!pObject || !pObject->IsContainer || !pRef || Cast<Actor>(pRef) || !pRef->baseForm ||
            pRef->baseForm->formType != FormType::Container)
            return;
        spdlog::info("ADR-0017 RecoveryRequired container {:X} local reverse delta {}", cSharedFormId, cReverseDelta);
        ApplyExactStackDelta(pRef, acData.Request.Stack, cReverseDelta);
        return;
    }

    if (auto* pRemote = m_world.try_get<RemoteComponent>(acData.SharedBinding.Entity))
    {
        if (acData.SharedNativeInstanceId != 0 && pRemote->CachedReference.InstanceId != acData.SharedNativeInstanceId)
            return;
    }
    auto* pActor = Cast<Actor>(TESForm::GetById(cSharedFormId));
    if (!pActor || pActor->formID == 0x14 || !pActor->GetNiNode())
        return;
    spdlog::info("ADR-0017 RecoveryRequired corpse {:X} local reverse delta {}", cSharedFormId, cReverseDelta);
    ApplyExactStackDelta(pActor, acData.Request.Stack, cReverseDelta);
}

void InventoryService::ReconcileSharedEndpoint(
    uint32_t aServerId, uint32_t aOwnershipEpoch, const Inventory::Entry& acStack,
    const InventoryTransfer::StackState& acAuthoritative, const QueuedInventoryBinding* apExpectedBinding,
    uint64_t aExpectedNativeInstanceId) noexcept
{
    if (aOwnershipEpoch == 0)
    {
        const auto entity = Utils::FindEntityByServerId(aServerId);
        if (!entity)
            return;
        auto* pObject = m_world.try_get<ObjectComponent>(*entity);
        const auto* pForm = m_world.try_get<FormIdComponent>(*entity);
        if (!pObject || !pObject->IsContainer || !pForm || pObject->Id != aServerId)
            return;
        if (apExpectedBinding && pObject->InventoryBinding.CreatedAt != apExpectedBinding->CreatedAt)
            return;
        if (acAuthoritative.Revision != 0 && !pObject->ConvergenceRevision.Accepts(acAuthoritative.Revision))
            return;

        auto* pRef = Cast<TESObjectREFR>(TESForm::GetById(pForm->Id));
        if (!pRef || Cast<Actor>(pRef) || !pRef->baseForm || pRef->baseForm->formType != FormType::Container)
            return;

        const int64_t cPendingDelta = ComputePendingSharedDelta(pForm->Id, acStack);
        const int64_t cCurrentCount = CountExactNativeStack(pRef, acStack);
        const int32_t cDelta = InventoryTransferReconcile::ComputeSharedReconciliationDelta(
            cCurrentCount, acAuthoritative.Count, cPendingDelta);
        if (cDelta != 0)
        {
            spdlog::info("ADR-0017 container {:X} reconcile: item {:X}:{:X} local {} -> target {} (auth {}, pending {}, rev {})",
                         pForm->Id, acStack.BaseId.ModId, acStack.BaseId.BaseId, cCurrentCount,
                         cCurrentCount + cDelta, acAuthoritative.Count, cPendingDelta, acAuthoritative.Revision);
            ApplyExactStackDelta(pRef, acStack, cDelta);
        }
        if (acAuthoritative.Revision != 0 && m_world.valid(*entity))
        {
            if (auto* pObjPost = m_world.try_get<ObjectComponent>(*entity); pObjPost && pObjPost->Id == aServerId)
                pObjPost->ConvergenceRevision.Record(acAuthoritative.Revision);
        }
        return;
    }

    // Actor endpoint (corpse or remote player replica; never overwrite local player 0x14 here).
    entt::entity actorEntity = entt::null;
    bool isRemote = false;
    {
        auto remoteView = m_world.view<RemoteComponent>(entt::exclude<LocalComponent>);
        for (auto entity : remoteView)
        {
            const auto& remote = remoteView.get<RemoteComponent>(entity);
            if (remote.Id == aServerId && remote.OwnershipEpoch == aOwnershipEpoch)
            {
                actorEntity = entity;
                isRemote = true;
                break;
            }
        }
    }
    if (actorEntity == entt::null)
    {
        auto localView = m_world.view<LocalComponent>();
        for (auto entity : localView)
        {
            const auto& local = localView.get<LocalComponent>(entity);
            if (local.Id == aServerId && local.OwnershipEpoch == aOwnershipEpoch)
            {
                actorEntity = entity;
                break;
            }
        }
    }
    if (actorEntity == entt::null)
        return;

    const auto* pForm = m_world.try_get<FormIdComponent>(actorEntity);
    if (!pForm || pForm->Id == 0x14)
        return;

    if (isRemote)
    {
        auto& remote = m_world.get<RemoteComponent>(actorEntity);
        if (apExpectedBinding && remote.InventoryBinding.CreatedAt != apExpectedBinding->CreatedAt)
            return;
        if (aExpectedNativeInstanceId != 0 && remote.CachedReference.InstanceId != aExpectedNativeInstanceId)
            return;
        if (acAuthoritative.Revision != 0 && acAuthoritative.Revision < remote.LastRecoveredInventoryRevision)
            return;

        if (auto* pWaiting = m_world.try_get<WaitingFor3D>(actorEntity))
        {
            int64_t currentSnap = 0;
            for (const auto& entry : pWaiting->SpawnRequest.InventoryContent.Entries)
            {
                if (entry.Count > 0 && entry.CanBeMerged(acStack))
                    currentSnap += entry.Count;
            }
            const int32_t cSnapDelta = InventoryTransferReconcile::ComputeSharedReconciliationDelta(
                currentSnap, acAuthoritative.Count, 0);
            if (cSnapDelta != 0)
            {
                Inventory::Entry change = acStack;
                change.Count = cSnapDelta;
                pWaiting->SpawnRequest.InventoryContent.AddOrRemoveEntry(change);
                pWaiting->MarkSnapshotChanged();
            }
            if (acAuthoritative.Revision != 0)
                remote.LastRecoveredInventoryRevision = acAuthoritative.Revision;
            return;
        }
    }
    else
    {
        auto& local = m_world.get<LocalComponent>(actorEntity);
        if (apExpectedBinding && local.InventoryBinding.CreatedAt != apExpectedBinding->CreatedAt)
            return;
        if (acAuthoritative.Revision != 0 && !local.ConvergenceRevision.Accepts(acAuthoritative.Revision))
            return;
    }

    auto* pActor = Cast<Actor>(TESForm::GetById(pForm->Id));
    if (!pActor || !pActor->GetNiNode())
        return;

    const int64_t cPendingDelta = ComputePendingSharedDelta(pForm->Id, acStack);
    const int64_t cCurrentCount = CountExactNativeStack(pActor, acStack);
    const int32_t cDelta = InventoryTransferReconcile::ComputeSharedReconciliationDelta(
        cCurrentCount, acAuthoritative.Count, cPendingDelta);
    if (cDelta != 0)
    {
        spdlog::info("ADR-0017 actor {:X} reconcile: item {:X}:{:X} local {} -> target {} (auth {}, pending {}, rev {})",
                     pForm->Id, acStack.BaseId.ModId, acStack.BaseId.BaseId, cCurrentCount,
                     cCurrentCount + cDelta, acAuthoritative.Count, cPendingDelta, acAuthoritative.Revision);
        ApplyExactStackDelta(pActor, acStack, cDelta);
    }

    if (acAuthoritative.Revision != 0 && m_world.valid(actorEntity))
    {
        if (isRemote)
        {
            if (auto* pRemotePost = m_world.try_get<RemoteComponent>(actorEntity);
                pRemotePost && pRemotePost->Id == aServerId && pRemotePost->OwnershipEpoch == aOwnershipEpoch)
                pRemotePost->LastRecoveredInventoryRevision = acAuthoritative.Revision;
        }
        else
        {
            if (auto* pLocalPost = m_world.try_get<LocalComponent>(actorEntity);
                pLocalPost && pLocalPost->Id == aServerId && pLocalPost->OwnershipEpoch == aOwnershipEpoch)
                pLocalPost->ConvergenceRevision.Record(acAuthoritative.Revision);
        }
    }
}

void InventoryService::RetainObservation(
    const InventoryTransfer::Endpoint& acBinding, const Inventory::Entry& acStack,
    const InventoryTransfer::StackState& acState) noexcept
{
    for (auto& existing : m_retainedObservations)
    {
        if (existing.Binding == acBinding && existing.Stack.CanBeMerged(acStack))
        {
            if (acState.Revision >= existing.State.Revision)
                existing.State = acState;
            return;
        }
    }
    if (m_retainedObservations.size() >= kMaxRetainedObservations)
        m_retainedObservations.pop_front();
    m_retainedObservations.push_back(RetainedObservation{acBinding, acStack, acState});
}

void InventoryService::DrainRetainedObservations() noexcept
{
    if (m_retainedObservations.empty() || !m_transport.IsOnline())
        return;

    std::deque<RetainedObservation> remaining;
    while (!m_retainedObservations.empty())
    {
        auto obs = std::move(m_retainedObservations.front());
        m_retainedObservations.pop_front();
        if (HasPendingLocalMutationForEndpoint(obs.Binding.ServerId, obs.Binding.OwnershipEpoch, 0))
        {
            remaining.push_back(std::move(obs));
            continue;
        }
        ReconcileSharedEndpoint(obs.Binding.ServerId, obs.Binding.OwnershipEpoch, obs.Stack, obs.State, nullptr, 0);
    }
    m_retainedObservations = std::move(remaining);
}

void InventoryService::FlushInventoryOutbox() noexcept
{
    if (!m_transport.IsOnline())
        return;

    using SendOutcome = TransportService::SendOutcome;
    using SendDisposition = InventoryOutbox::SendDisposition;
    const auto now = std::chrono::steady_clock::now();

    // Phase 0: resolve any cross-session pending transfer recovery before issuing new mutations.
    if (m_pendingRecoveryTransfer)
    {
        if (!(m_transport.GetCapabilities() & kCapInventoryTransfer))
        {
            const int32_t cDelta = InventoryTransferReconcile::ComputePlayerCompensationDelta(
                m_pendingRecoveryTransfer->CapturedQuantity, 0, m_pendingRecoveryTransfer->IsWithdraw);
            ApplyPlayerDeltaCompensation(m_pendingRecoveryTransfer->OriginalRequest.Stack, cDelta);
            QueueNewSessionPlayerSync(m_pendingRecoveryTransfer->OriginalRequest.Stack, cDelta,
                                      m_pendingRecoveryTransfer->ReservedSyncOperationId);
            m_pendingRecoveryTransfer.reset();
        }
        else if (now >= m_pendingRecoveryTransfer->NextRetryAt)
        {
            if (m_pendingRecoveryTransfer->Attempts >= kMaxRecoveryAttempts)
            {
                spdlog::warn("ADR-0017 cross-session recovery timed out for op {}; compensating local player delta and syncing to new session",
                             m_pendingRecoveryTransfer->OriginalRequest.Transfer.OperationId);
                const int32_t cDelta = InventoryTransferReconcile::ComputePlayerCompensationDelta(
                    m_pendingRecoveryTransfer->CapturedQuantity, 0, m_pendingRecoveryTransfer->IsWithdraw);
                ApplyPlayerDeltaCompensation(m_pendingRecoveryTransfer->OriginalRequest.Stack, cDelta);
                QueueNewSessionPlayerSync(m_pendingRecoveryTransfer->OriginalRequest.Stack, cDelta,
                                          m_pendingRecoveryTransfer->ReservedSyncOperationId);
                m_pendingRecoveryTransfer.reset();
            }
            else
            {
                RequestInventoryTransferRecovery rec{};
                rec.OriginalSession = m_pendingRecoveryTransfer->OriginalSession;
                rec.OriginalRequest = m_pendingRecoveryTransfer->OriginalRequest;
                if (m_transport.SendWithOutcome(rec) == SendOutcome::Admitted)
                {
                    ++m_pendingRecoveryTransfer->Attempts;
                    m_pendingRecoveryTransfer->NextRetryAt = now + kTransferRetryInterval;
                }
                return;
            }
        }
        else
        {
            return;
        }
    }

    // Phase 0.5 (ADR17-F1): synchronize any cross-session player compensation delta to the new server
    // session once local player 0x14 is bound, before flushing subsequent operations.
    while (!m_pendingNewSessionPlayerSync.empty())
    {
        auto view = m_world.view<FormIdComponent, LocalComponent>();
        LocalComponent* pPlayerLocal = nullptr;
        for (auto entity : view)
        {
            if (view.get<FormIdComponent>(entity).Id == 0x14)
            {
                pPlayerLocal = &view.get<LocalComponent>(entity);
                break;
            }
        }
        if (!pPlayerLocal || pPlayerLocal->OwnershipEpoch == 0)
            return; // Wait until AssignCharacterResponse binds local player 0x14 in the new session.

        auto& sync = m_pendingNewSessionPlayerSync.front();

        RequestInventoryChanges syncReq{};
        syncReq.ServerId = pPlayerLocal->Id;
        syncReq.OwnershipEpoch = pPlayerLocal->OwnershipEpoch;
        syncReq.Item = sync.Stack;
        syncReq.Item.Count = sync.Delta;
        syncReq.Drop = false;
        syncReq.UpdateClients = true;
        syncReq.OperationId = sync.OperationId;

        const SendOutcome outcome = m_transport.SendWithOutcome(syncReq);
        if (outcome == SendOutcome::Admitted)
        {
            pPlayerLocal->InventoryBinding.LastSentOperation =
                std::max(pPlayerLocal->InventoryBinding.LastSentOperation, sync.OperationId);
            spdlog::info("ADR-0017 synced cross-session player compensation op {} (item {:X}:{:X}, delta {}) to new session",
                         sync.OperationId, sync.Stack.BaseId.ModId, sync.Stack.BaseId.BaseId, sync.Delta);
            m_pendingNewSessionPlayerSync.pop_front();
            continue;
        }
        if (outcome == SendOutcome::ExceedsMessageCapacity)
        {
            pPlayerLocal->InventoryBinding.SendFailed = true;
            m_pendingNewSessionPlayerSync.pop_front();
            continue;
        }
        return; // Transient refusal: retry on next update before flushing later ops.
    }

    // Phase 1: progress the active in-flight paired transfer (at most one per session).
    if (m_activeTransfer)
    {
        if (m_activeTransfer->CurrentPhase == ActiveTransferState::Phase::AwaitingReceiptAdmission)
        {
            const SendOutcome outcome = m_transport.SendWithOutcome(m_activeTransfer->Receipt);
            if (outcome == SendOutcome::Admitted)
            {
                const uint64_t cOpId = m_activeTransfer->Data.Request.Transfer.OperationId;
                if (auto* pPlayerBinding = ResolveQueuedBinding(m_activeTransfer->PlayerBinding))
                {
                    pPlayerBinding->LastSentOperation = std::max(pPlayerBinding->LastSentOperation, cOpId);
                    if (pPlayerBinding->QueuedOperations != 0)
                        --pPlayerBinding->QueuedOperations;
                }
                if (auto* pSharedBinding = ResolveQueuedBinding(m_activeTransfer->Data.SharedBinding))
                {
                    pSharedBinding->LastSentOperation = std::max(pSharedBinding->LastSentOperation, cOpId);
                    if (pSharedBinding->QueuedOperations != 0)
                        --pSharedBinding->QueuedOperations;
                }
                m_activeTransfer.reset();
                DrainRetainedObservations();
            }
            else
            {
                return;
            }
        }
        else
        {
            if (now >= m_activeTransfer->NextRetryAt)
            {
                const SendOutcome outcome = m_transport.SendWithOutcome(m_activeTransfer->Data.Request);
                if (outcome == SendOutcome::Admitted)
                {
                    ++m_activeTransfer->ResendCount;
                    m_activeTransfer->NextRetryAt = now + kTransferRetryInterval;
                }
            }
            return;
        }
    }

    if (m_inventoryOutbox.Empty())
    {
        DrainRetainedObservations();
        return;
    }

    // Phase 2: drain unified FIFO outbox in strict OperationId order; stop immediately if a paired
    // transfer becomes active or if transport refuses transiently; unblock permanently oversize
    // heads (Astra I3) without wedging unrelated bindings.
    const size_t cSent = m_inventoryOutbox.FlushWithDisposition(
        [this](const QueuedInventoryBinding& acQueued) { return ResolveQueuedBinding(acQueued) != nullptr; },
        [this, now](const QueuedInventoryItem& acItem) -> SendDisposition
        {
            if (m_activeTransfer)
                return SendDisposition::RetryLater;

            if (!acItem.IsTransfer)
            {
                const SendOutcome outcome = m_transport.SendWithOutcome(acItem.Change);
                if (outcome == SendOutcome::Admitted)
                    return SendDisposition::Admitted;
                if (outcome == SendOutcome::ExceedsMessageCapacity)
                    return SendDisposition::Unrepresentable;
                return SendDisposition::RetryLater;
            }

            if (acItem.Transfer.SessionToken != m_transport.GetTransferSessionToken())
                return SendDisposition::Unrepresentable;

            const SendOutcome outcome = m_transport.SendWithOutcome(acItem.Transfer.Request);
            if (outcome == SendOutcome::Admitted)
                return SendDisposition::Admitted;
            if (outcome == SendOutcome::ExceedsMessageCapacity)
                return SendDisposition::Unrepresentable;
            return SendDisposition::RetryLater;
        },
        [this, now](const InventoryOutbox::Entry& acEntry)
        {
            if (!acEntry.Request.IsTransfer)
            {
                if (auto* pBinding = ResolveQueuedBinding(acEntry.Binding))
                {
                    pBinding->LastSentOperation = std::max(pBinding->LastSentOperation, acEntry.Request.Change.OperationId);
                    if (pBinding->QueuedOperations != 0)
                        --pBinding->QueuedOperations;
                }
                return;
            }

            ActiveTransferState active{};
            active.CurrentPhase = ActiveTransferState::Phase::AwaitingResult;
            active.PlayerBinding = acEntry.Binding;
            active.Data = acEntry.Request.Transfer;
            active.NextRetryAt = now + kTransferRetryInterval;
            m_activeTransfer.emplace(std::move(active));
        },
        [this](const InventoryOutbox::Entry& acEntry)
        {
            if (acEntry.Request.IsTransfer)
            {
                if (auto* pSharedBinding = ResolveQueuedBinding(acEntry.Request.Transfer.SharedBinding))
                {
                    if (pSharedBinding->QueuedOperations != 0)
                        --pSharedBinding->QueuedOperations;
                }
                spdlog::debug("Discarded queued paired transfer {}: binding was replaced",
                              acEntry.Request.Transfer.Request.Transfer.OperationId);
            }
            else
            {
                spdlog::debug("Discarded queued inventory request {} for server id {:X}: its binding was replaced",
                              acEntry.Request.Change.OperationId, acEntry.Binding.ServerId);
            }
        },
        [this](const InventoryOutbox::Entry& acEntry)
        {
            // Astra I3: permanently unrepresentable head must never wedge unrelated targets up to kCapacity.
            if (acEntry.Request.IsTransfer)
            {
                const auto& t = acEntry.Request.Transfer;
                spdlog::error("Astra I3: paired inventory transfer {} exceeds wire capacity or session changed; reversing local player delta and unblocking outbox",
                              t.Request.Transfer.OperationId);
                ApplyPlayerDeltaCompensation(
                    t.Request.Stack,
                    InventoryTransferReconcile::ComputePlayerCompensationDelta(t.CapturedQuantity, 0, t.IsWithdraw));
                if (auto* pPlayerBinding = ResolveQueuedBinding(acEntry.Binding))
                {
                    pPlayerBinding->SendFailed = true;
                    if (pPlayerBinding->QueuedOperations != 0)
                        --pPlayerBinding->QueuedOperations;
                }
                if (auto* pSharedBinding = ResolveQueuedBinding(t.SharedBinding))
                {
                    pSharedBinding->SendFailed = true;
                    if (pSharedBinding->QueuedOperations != 0)
                        --pSharedBinding->QueuedOperations;
                }
            }
            else
            {
                spdlog::error("Astra I3: inventory operation {} for server id {:X} epoch {} exceeds wire capacity; marking binding for recovery and unblocking outbox",
                              acEntry.Request.Change.OperationId, acEntry.Request.Change.ServerId, acEntry.Request.Change.OwnershipEpoch);
                if (auto* pBinding = ResolveQueuedBinding(acEntry.Binding))
                {
                    pBinding->SendFailed = true;
                    if (pBinding->QueuedOperations != 0)
                        --pBinding->QueuedOperations;
                }
            }
        });
    if (cSent != 0 && m_inventoryOutbox.Empty() && !m_activeTransfer)
    {
        spdlog::debug("The transport admitted {} queued inventory operation(s)", cSent);
        DrainRetainedObservations();
    }
}

void InventoryService::OnConnected(const ConnectedEvent&) noexcept
{
    if (m_pendingRecoveryTransfer)
    {
        m_pendingRecoveryTransfer->NextRetryAt = {};
        FlushInventoryOutbox();
    }
}

void InventoryService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    m_retainedObservations.clear();
    // On disconnect, any unsent new-session player sync already applied locally to 0x14 will be
    // included in the next session's AssignCharacterRequest InitialInventory automatically.
    m_pendingNewSessionPlayerSync.clear();

    if (m_activeTransfer)
    {
        if (m_activeTransfer->CurrentPhase == ActiveTransferState::Phase::AwaitingResult)
        {
            // Preserve the exact original intent + SessionToken so the next connection can prove
            // whether the server committed before disconnect (never re-submitting as a new transfer).
            PendingRecoveryState rec{};
            rec.OriginalSession = m_activeTransfer->Data.SessionToken;
            rec.OriginalRequest = m_activeTransfer->Data.Request;
            rec.CapturedQuantity = m_activeTransfer->Data.CapturedQuantity;
            rec.IsWithdraw = m_activeTransfer->Data.IsWithdraw;
            // Reserve a strictly earlier OperationId before any new-session operation can be stamped,
            // so Phase 0.5 compensation sync always precedes new-session outbox operations on the server.
            rec.ReservedSyncOperationId = InventoryMutation::NextStamp();
            m_pendingRecoveryTransfer.emplace(std::move(rec));
            spdlog::info("Session ended with unresolved paired transfer {}; armed cross-session recovery query",
                         m_pendingRecoveryTransfer->OriginalRequest.Transfer.OperationId);
        }
        m_activeTransfer.reset();
    }

    if (m_inventoryOutbox.Empty())
        return;

    spdlog::warn("Session ended with {} inventory request(s) the transport never admitted", m_inventoryOutbox.Size());
    m_inventoryOutbox.Clear(
        [this](const InventoryOutbox::Entry& acEntry)
        {
            if (auto* pBinding = ResolveQueuedBinding(acEntry.Binding))
            {
                pBinding->SendFailed = true;
                pBinding->QueuedOperations = 0;
            }
            if (acEntry.Request.IsTransfer)
            {
                if (auto* pSharedBinding = ResolveQueuedBinding(acEntry.Request.Transfer.SharedBinding))
                {
                    pSharedBinding->SendFailed = true;
                    pSharedBinding->QueuedOperations = 0;
                }
                // Never admitted to the server: reverse local optimistic player delta cleanly.
                ApplyPlayerDeltaCompensation(
                    acEntry.Request.Transfer.Request.Stack,
                    InventoryTransferReconcile::ComputePlayerCompensationDelta(
                        acEntry.Request.Transfer.CapturedQuantity, 0, acEntry.Request.Transfer.IsWithdraw));
            }
        });
}

void InventoryService::OnNotifyInventoryTransferResult(const NotifyInventoryTransferResult& acMessage) noexcept
{
    if (!m_transport.IsOnline() || !(m_transport.GetCapabilities() & kCapInventoryTransfer))
        return;

    // Branch A: cross-session recovery response for an interrupted prior session.
    if (m_pendingRecoveryTransfer &&
        m_pendingRecoveryTransfer->OriginalRequest.Transfer == acMessage.Transfer)
    {
        const uint32_t cCaptured = m_pendingRecoveryTransfer->CapturedQuantity;
        const uint32_t cApplied = (acMessage.Result == InventoryTransfer::Result::Applied && acMessage.AppliedQuantity <= cCaptured)
            ? acMessage.AppliedQuantity : 0u;
        const int32_t cPlayerDelta = InventoryTransferReconcile::ComputePlayerCompensationDelta(
            cCaptured, cApplied, m_pendingRecoveryTransfer->IsWithdraw);
        spdlog::info("ADR-0017 cross-session recovery op {} resolved: result={} applied={}/{} player_delta={}",
                     acMessage.Transfer.OperationId, static_cast<int>(acMessage.Result), cApplied, cCaptured, cPlayerDelta);
        ApplyPlayerDeltaCompensation(m_pendingRecoveryTransfer->OriginalRequest.Stack, cPlayerDelta);
        QueueNewSessionPlayerSync(m_pendingRecoveryTransfer->OriginalRequest.Stack, cPlayerDelta,
                                  m_pendingRecoveryTransfer->ReservedSyncOperationId);
        m_pendingRecoveryTransfer.reset();
        FlushInventoryOutbox();
        return;
    }

    // Branch B: live session active transfer result.
    if (!m_activeTransfer || m_activeTransfer->CurrentPhase != ActiveTransferState::Phase::AwaitingResult)
        return;
    if (m_activeTransfer->Data.Request.Transfer != acMessage.Transfer)
        return;

    const auto& data = m_activeTransfer->Data;
    if (acMessage.Result == InventoryTransfer::Result::Applied && acMessage.AppliedQuantity > data.CapturedQuantity)
    {
        spdlog::warn("Ignored inconsistent NotifyInventoryTransferResult op {}: applied {} > captured {}",
                     acMessage.Transfer.OperationId, acMessage.AppliedQuantity, data.CapturedQuantity);
        return;
    }

    // ADR17-F3: RecoveryRequired in a live session means the server did not store this operation
    // (stale/altered intent or server-side precondition). Reverse both local optimistic legs without
    // sending a spurious InventoryTransferApplied receipt, and unblock the outbox.
    if (acMessage.Result == InventoryTransfer::Result::RecoveryRequired)
    {
        const int32_t cPlayerDelta = InventoryTransferReconcile::ComputePlayerCompensationDelta(
            data.CapturedQuantity, 0, data.IsWithdraw);
        spdlog::warn("ADR-0017 live transfer op {} returned RecoveryRequired; reversing local player (delta {}) and shared endpoint without receipt",
                     acMessage.Transfer.OperationId, cPlayerDelta);
        ApplyPlayerDeltaCompensation(data.Request.Stack, cPlayerDelta);
        ReverseLocalSharedEndpointDelta(data);
        if (auto* pPlayerBinding = ResolveQueuedBinding(m_activeTransfer->PlayerBinding))
        {
            pPlayerBinding->SendFailed = true;
            if (pPlayerBinding->QueuedOperations != 0)
                --pPlayerBinding->QueuedOperations;
        }
        if (auto* pSharedBinding = ResolveQueuedBinding(data.SharedBinding))
        {
            pSharedBinding->SendFailed = true;
            if (pSharedBinding->QueuedOperations != 0)
                --pSharedBinding->QueuedOperations;
        }
        m_activeTransfer.reset();
        DrainRetainedObservations();
        FlushInventoryOutbox();
        return;
    }

    const uint32_t cApplied = acMessage.Result == InventoryTransfer::Result::Applied ? acMessage.AppliedQuantity : 0u;
    const int32_t cPlayerDelta = InventoryTransferReconcile::ComputePlayerCompensationDelta(
        data.CapturedQuantity, cApplied, data.IsWithdraw);

    spdlog::info("ADR-0017 transfer result op {}: result={} applied={}/{} player_delta={}",
                 acMessage.Transfer.OperationId, static_cast<int>(acMessage.Result),
                 cApplied, data.CapturedQuantity, cPlayerDelta);

    // 1. Compensate sender's own player inventory by additive delta (preserves subsequent mutations).
    ApplyPlayerDeltaCompensation(data.Request.Stack, cPlayerDelta);

    // 2. Reconcile the shared endpoint (chest or corpse) against authoritative count + queued local deltas.
    const auto& sharedState = data.IsWithdraw ? acMessage.Source : acMessage.Destination;
    if (sharedState.has_value())
    {
        ReconcileSharedEndpoint(
            data.SharedBinding.ServerId, data.SharedBinding.OwnershipEpoch, data.Request.Stack,
            *sharedState, &data.SharedBinding, data.SharedNativeInstanceId);
    }

    // 3. Advance to receipt admission before unlocking subsequent queued operations.
    m_activeTransfer->Receipt.Transfer = acMessage.Transfer;
    m_activeTransfer->CurrentPhase = ActiveTransferState::Phase::AwaitingReceiptAdmission;
    FlushInventoryOutbox();
}

void InventoryService::OnNotifyInventoryTransferObservation(const NotifyInventoryTransferObservation& acMessage) noexcept
{
    if (!m_transport.IsOnline() || !(m_transport.GetCapabilities() & kCapInventoryTransfer))
        return;

    const auto applyOrRetain = [this, &acMessage](const std::optional<NotifyInventoryTransferObservation::EndpointState>& acEndpoint)
    {
        if (!acEndpoint)
            return;
        if (HasPendingLocalMutationForEndpoint(acEndpoint->Binding.ServerId, acEndpoint->Binding.OwnershipEpoch, 0))
        {
            RetainObservation(acEndpoint->Binding, acMessage.Stack, acEndpoint->Stack);
            return;
        }
        ReconcileSharedEndpoint(acEndpoint->Binding.ServerId, acEndpoint->Binding.OwnershipEpoch, acMessage.Stack,
                                acEndpoint->Stack, nullptr, 0);
    };

    applyOrRetain(acMessage.Source);
    applyOrRetain(acMessage.Destination);
}

void InventoryService::OnEquipmentChangeEvent(const EquipmentChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();

    const auto iter = std::find_if(std::begin(view), std::end(view), [view, formId = acEvent.ActorId](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (iter == std::end(view))
        return;

    auto* pLocalComponent = m_world.try_get<LocalComponent>(*iter);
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
            DrawWeaponRequest request;
            request.Id = localComponent.Id;
            request.IsWeaponDrawn = isWeaponDrawn;
            request.OwnershipEpoch = localComponent.OwnershipEpoch;

            // QA-DEF-02 (EVR-01 sibling): advance local drawn cache only when transport admits the request.
            localComponent.IsWeaponDrawn = ActorNativeGuard::NextAdmittedWeaponDrawnState(
                localComponent.IsWeaponDrawn, isWeaponDrawn, m_transport.Send(request));
        }
    }
}
