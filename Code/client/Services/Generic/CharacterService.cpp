#include "Forms/TESObjectCELL.h"
#include <EngineBridge/ActorBindingTracker.h>
#include <LifecycleRecorder.h>
#include "Forms/TESWorldSpace.h"
#include "Services/PapyrusService.h"
#include <Services/PartyService.h>

#include <Services/CharacterService.h>
#include <Services/QuestService.h>
#include <Services/TransportService.h>

#include <Games/References.h>
#include <AI/AIProcess.h>
#include <Games/Misc/SubtitleManager.h>

#include <Forms/TESNPC.h>
#include <Interface/UI.h>
#include <Forms/TESQuest.h>

#include <BranchInfo.h>
#include <Components.h>

#include <Systems/InterpolationSystem.h>
#include <Systems/AnimationSystem.h>
#include <Systems/CacheSystem.h>
#include <Systems/FaceGenSystem.h>
#include <Systems/LeveledNpcSystem.h>

#include <Events/ActorAddedEvent.h>
#include <Events/ActorRemovedEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/ConnectedEvent.h>
#include <Events/DisconnectedEvent.h>
#include <Events/MountEvent.h>
#include <Events/InitPackageEvent.h>
#include <Events/BeastFormChangeEvent.h>
#include <Events/AddExperienceEvent.h>
#include <Events/DialogueEvent.h>
#include <Events/SubtitleEvent.h>
#include <Events/MoveActorEvent.h>
#include <Events/PartyJoinedEvent.h>

#include <Structs/ActionEvent.h>
#include <Messages/AssignCharacterRequest.h>
#include <OwnershipEpoch.h>

#include <charconv>
#include <ActorNativeGuard.h>
#include <QuestEntityRegistry.h>
#include <Messages/AssignCharacterResponse.h>
#include <Messages/ServerReferencesMoveRequest.h>
#include <Messages/ClientReferencesMoveRequest.h>
#include <Protocol.h>
#include <Messages/RequestActionEvents.h>
#include <Messages/NotifyActionEvents.h>
#include <Messages/CharacterSpawnRequest.h>
#include <Messages/RequestFactionsChanges.h>
#include <Messages/NotifyFactionsChanges.h>
#include <Messages/NotifyRemoveCharacter.h>
#include <Messages/RequestOwnershipTransfer.h>
#include <Messages/NotifyOwnershipTransfer.h>
#include <Messages/RequestOwnershipClaim.h>
#include <Messages/MountRequest.h>
#include <Messages/NotifyMount.h>
#include <Messages/NewPackageRequest.h>
#include <Messages/NotifyNewPackage.h>
#include <Messages/RequestRespawn.h>
#include <Messages/NotifyRespawn.h>
#include <Messages/SyncExperienceRequest.h>
#include <Messages/NotifySyncExperience.h>
#include <Messages/DialogueRequest.h>
#include <Messages/NotifyDialogue.h>
#include <Messages/SubtitleRequest.h>
#include <Messages/NotifySubtitle.h>
#include <Messages/NotifyActorTeleport.h>

#include <World.h>
#include <Games/TES.h>

CharacterService::CharacterService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport) noexcept
    : m_world(aWorld)
    , m_dispatcher(aDispatcher)
    , m_transport(aTransport)
{
    m_referenceAddedConnection = m_dispatcher.sink<ActorAddedEvent>().connect<&CharacterService::OnActorAdded>(this);
    m_referenceRemovedConnection = m_dispatcher.sink<ActorRemovedEvent>().connect<&CharacterService::OnActorRemoved>(this);

    m_updateConnection = m_dispatcher.sink<UpdateEvent>().connect<&CharacterService::OnUpdate>(this);
    m_actionConnection = m_dispatcher.sink<ActionEvent>().connect<&CharacterService::OnActionEvent>(this);

    m_connectedConnection = m_dispatcher.sink<ConnectedEvent>().connect<&CharacterService::OnConnected>(this);
    m_disconnectedConnection = m_dispatcher.sink<DisconnectedEvent>().connect<&CharacterService::OnDisconnected>(this);

    m_assignCharacterConnection = m_dispatcher.sink<AssignCharacterResponse>().connect<&CharacterService::OnAssignCharacter>(this);
    m_characterSpawnConnection = m_dispatcher.sink<CharacterSpawnRequest>().connect<&CharacterService::OnCharacterSpawn>(this);
    m_referenceMovementSnapshotConnection = m_dispatcher.sink<ServerReferencesMoveRequest>().connect<&CharacterService::OnReferencesMoveRequest>(this);
    m_actionEventsConnection = m_dispatcher.sink<NotifyActionEvents>().connect<&CharacterService::OnNotifyActionEvents>(this);
    m_factionsConnection = m_dispatcher.sink<NotifyFactionsChanges>().connect<&CharacterService::OnFactionsChanges>(this);
    m_ownershipTransferConnection = m_dispatcher.sink<NotifyOwnershipTransfer>().connect<&CharacterService::OnOwnershipTransfer>(this);
    m_removeCharacterConnection = m_dispatcher.sink<NotifyRemoveCharacter>().connect<&CharacterService::OnRemoveCharacter>(this);

    m_mountConnection = m_dispatcher.sink<MountEvent>().connect<&CharacterService::OnMountEvent>(this);
    m_notifyMountConnection = m_dispatcher.sink<NotifyMount>().connect<&CharacterService::OnNotifyMount>(this);

    m_initPackageConnection = m_dispatcher.sink<InitPackageEvent>().connect<&CharacterService::OnInitPackageEvent>(this);
    m_newPackageConnection = m_dispatcher.sink<NotifyNewPackage>().connect<&CharacterService::OnNotifyNewPackage>(this);

    m_notifyRespawnConnection = m_dispatcher.sink<NotifyRespawn>().connect<&CharacterService::OnNotifyRespawn>(this);
    m_beastFormChangeConnection = m_dispatcher.sink<BeastFormChangeEvent>().connect<&CharacterService::OnBeastFormChange>(this);

    m_addExperienceEventConnection = m_dispatcher.sink<AddExperienceEvent>().connect<&CharacterService::OnAddExperienceEvent>(this);
    m_syncExperienceConnection = m_dispatcher.sink<NotifySyncExperience>().connect<&CharacterService::OnNotifySyncExperience>(this);

    m_dialogueEventConnection = m_dispatcher.sink<DialogueEvent>().connect<&CharacterService::OnDialogueEvent>(this);
    m_dialogueSyncConnection = m_dispatcher.sink<NotifyDialogue>().connect<&CharacterService::OnNotifyDialogue>(this);

    m_subtitleEventConnection = m_dispatcher.sink<SubtitleEvent>().connect<&CharacterService::OnSubtitleEvent>(this);
    m_subtitleSyncConnection = m_dispatcher.sink<NotifySubtitle>().connect<&CharacterService::OnNotifySubtitle>(this);

    m_actorTeleportConnection = m_dispatcher.sink<NotifyActorTeleport>().connect<&CharacterService::OnNotifyActorTeleport>(this);

    m_partyJoinedConnection = aDispatcher.sink<PartyJoinedEvent>().connect<&CharacterService::OnPartyJoinedEvent>(this);
}

void CharacterService::DeleteRemoteEntityComponents(entt::entity aEntity) const noexcept
{
    m_world.remove<FaceGenComponent, InterpolationComponent, RemoteAnimationComponent, RemoteComponent, CacheComponent, WaitingFor3D, PlayerComponent>(aEntity);
}

void CharacterService::DeclineOwnership(const uint32_t aServerId, const uint32_t aOwnershipEpoch) const noexcept
{
    constexpr size_t kMaxPendingOwnershipDeclines = 1024;

    RequestOwnershipTransfer request{};
    request.ServerId = aServerId;
    request.OwnershipEpoch = aOwnershipEpoch;
    request.Reason = OwnershipReleaseReason::DeclineGrant;
    if (m_transport.Send(request))
    {
        if (const auto it = m_pendingOwnershipDeclines.find(aServerId);
            it != m_pendingOwnershipDeclines.end() && it->second <= aOwnershipEpoch)
            m_pendingOwnershipDeclines.erase(it);
        return;
    }

    // QA-DEF-03 (EVR-01 sibling): retain refused DeclineGrant requests so RunPendingOwnershipDeclines
    // retries them instead of leaving split-brain ownership between server and client.
    if (auto it = m_pendingOwnershipDeclines.find(aServerId); it != m_pendingOwnershipDeclines.end())
    {
        if (aOwnershipEpoch > it->second)
            it.value() = aOwnershipEpoch;
    }
    else if (m_pendingOwnershipDeclines.size() < kMaxPendingOwnershipDeclines)
    {
        m_pendingOwnershipDeclines.emplace(aServerId, aOwnershipEpoch);
    }
    else
    {
        spdlog::warn("Pending ownership decline queue full ({}); dropped decline for server id {:X} epoch {}",
            kMaxPendingOwnershipDeclines, aServerId, aOwnershipEpoch);
    }
}

namespace
{
constexpr uint32_t kLifecycleUnknown = 0xFFFFFFFFu;

// EVB-REV-BUG05-01: fault injection for in-game validation, compiled into every non-master build and inert unless the
// environment sets TP_FAULT_LOSE_REMOTE_SPAWN=<n>: the next n temporary remote spawn attempts (immediate, deferred
// creation and the deferred cached MoveTo) abandon their actor, as the 2026-12-05 session did. It drives the client
// recovery paths only; it does not reproduce the unknown native cause. Update thread only.
bool ConsumeLostSpawnFault() noexcept
{
#if (!IS_MASTER)
    static int s_remaining = []() noexcept {
        char value[16]{};
        const DWORD cLen = GetEnvironmentVariableA("TP_FAULT_LOSE_REMOTE_SPAWN", value, static_cast<DWORD>(sizeof(value)));
        int count = 0;
        if (cLen == 0 || cLen >= sizeof(value) || std::from_chars(value, value + cLen, count).ec != std::errc{})
            return 0;
        return std::max(0, count);
    }();
    if (s_remaining <= 0)
        return false;
    --s_remaining;
    spdlog::warn("[fault] TP_FAULT_LOSE_REMOTE_SPAWN: abandoning a remote spawn attempt ({} left)", s_remaining);
    return true;
#else
    return false;
#endif
}

// EVB-REV-BUG05-01 F1-R2-1: number of pending entities (no FormIdComponent) other than aSelf that cache aFormId.
uint32_t CountOtherCachedClaims(World& aWorld, const entt::entity aSelf, const uint32_t aFormId) noexcept
{
    if (aFormId == 0u)
        return 0u;
    auto view = aWorld.view<RemoteComponent>(entt::exclude<FormIdComponent>);
    return static_cast<uint32_t>(std::count_if(std::begin(view), std::end(view), [&](const entt::entity aOther) {
        return aOther != aSelf && view.get<RemoteComponent>(aOther).CachedRefId == aFormId;
    }));
}

bool IsFormBoundByOtherEntity(World& aWorld, entt::entity aSelf, uint32_t aFormId) noexcept;

// EVB-REV-BUG05-01 F1 / F1-R2-1: whether a pending entity may keep using its cached actor (see IsCachedSpawnActorUsable).
bool IsCachedSpawnActorUsableFor(World& aWorld, const entt::entity aSelf, const uint32_t aFormId, Actor* apActor) noexcept
{
    if (aFormId == 0u || !apActor)
        return false;
    const auto* pExtension = apActor->GetExtension();
    return ActorNativeGuard::IsCachedSpawnActorUsable(
        true, IsFormBoundByOtherEntity(aWorld, aSelf, aFormId), CountOtherCachedClaims(aWorld, aSelf, aFormId) != 0u,
        ActorNativeGuard::IsTemporaryReferenceId(aFormId), pExtension && pExtension->IsRemote());
}

// EVB-REV-BUG05-01 F1: true when an entity other than aSelf binds aFormId through FormIdComponent.
bool IsFormBoundByOtherEntity(World& aWorld, const entt::entity aSelf, const uint32_t aFormId) noexcept
{
    if (aFormId == 0u)
        return false;
    auto view = aWorld.view<FormIdComponent>();
    return std::any_of(std::begin(view), std::end(view), [&](const entt::entity aOther) {
        return aOther != aSelf && view.get<FormIdComponent>(aOther).Id == aFormId;
    });
}

// STAB-019: one parseable line per actor lifecycle transition ("actor_lifecycle event=... form=... server=...
// epoch=... owner=..."), debug level only. spdlog checks the level before formatting, so this costs a single
// comparison at the default info level. Use TP_CLIENT_LOG_LEVEL=debug to enable. 0xFFFFFFFF = not known here.
void LogActorLifecycle(const char* apEvent, const uint32_t aFormId, const uint32_t aServerId, const uint32_t aEpoch, const uint32_t aOwnerId) noexcept
{
    spdlog::debug("actor_lifecycle event={} form={:X} server={:X} epoch={} owner={:X}", apEvent, aFormId, aServerId, aEpoch, aOwnerId);

    // The flight recorder keeps the same transitions in a bounded ring that survives into a crash dump.
    if (Lifecycle::Recorder::Get().Enabled())
    {
        struct Mapping
        {
            const char* Name;
            Lifecycle::Event Event;
        };
        static constexpr Mapping kMappings[] = {{"removed", Lifecycle::Event::ActorRemoved},
                                                {"spawn_request", Lifecycle::Event::ActorSpawnRequested},
                                                {"ownership_gained", Lifecycle::Event::OwnershipGained},
                                                {"owner_changed", Lifecycle::Event::OwnershipChanged},
                                                {"kill_to_match", Lifecycle::Event::KillToMatch},
                                                {"respawn_to_match", Lifecycle::Event::RespawnToMatch}};
        Lifecycle::Event event = Lifecycle::Event::Unknown;
        for (const auto& mapping : kMappings)
        {
            if (std::strcmp(mapping.Name, apEvent) == 0)
            {
                event = mapping.Event;
                break;
            }
        }
        const uint32_t cBindingGen = aServerId != kLifecycleUnknown ? World::Get().GetActorBindings().GetGeneration(aServerId) : 0u;
        Lifecycle::Recorder::Get().Record(event, Lifecycle::Phase::Point, aServerId, aFormId, aEpoch, aOwnerId, 0, cBindingGen);
    }
}

struct ReconciliationBinding
{
    static std::optional<ReconciliationBinding> Capture(World& aWorld, const entt::entity aEntity, const uint32_t aEpoch) noexcept
    {
        const auto* pForm = aWorld.try_get<FormIdComponent>(aEntity);
        const auto* pLocal = aWorld.try_get<LocalComponent>(aEntity);
        const auto* pRemote = aWorld.try_get<RemoteComponent>(aEntity);
        if (!pForm || (pLocal != nullptr) == (pRemote != nullptr))
            return std::nullopt;

        const uint32_t cServerId = pLocal ? pLocal->Id : pRemote->Id;
        const uint32_t cEpoch = pLocal ? pLocal->OwnershipEpoch : pRemote->OwnershipEpoch;
        auto& bindings = aWorld.GetActorBindings();
        const uint32_t cGeneration = bindings.GetGeneration(cServerId);
        if (cEpoch == 0 || cEpoch != aEpoch || cGeneration == 0)
            return std::nullopt;

        return ReconciliationBinding{aEntity, pForm->Id, cServerId, cEpoch, cGeneration, bindings.GetSession(), pLocal != nullptr};
    }

    Actor* Resolve(World& aWorld) const noexcept
    {
        auto& bindings = aWorld.GetActorBindings();
        if (!aWorld.valid(Entity) || bindings.GetSession() != Session || !bindings.IsBindingCurrent(ServerId, Epoch, Generation))
            return nullptr;

        const auto* pForm = aWorld.try_get<FormIdComponent>(Entity);
        const auto* pLocal = aWorld.try_get<LocalComponent>(Entity);
        const auto* pRemote = aWorld.try_get<RemoteComponent>(Entity);
        if (!pForm || pForm->Id != FormId)
            return nullptr;
        if (Local ? (!pLocal || pRemote || pLocal->Id != ServerId || pLocal->OwnershipEpoch != Epoch)
                  : (!pRemote || pLocal || pRemote->Id != ServerId || pRemote->OwnershipEpoch != Epoch))
            return nullptr;
        return Cast<Actor>(TESForm::GetById(FormId));
    }

    entt::entity Entity;
    uint32_t FormId;
    uint32_t ServerId;
    uint32_t Epoch;
    uint32_t Generation;
    uint32_t Session;
    bool Local;
};

ActorValues SanitizeActorValuesBeforeKill(const ActorValues& acValues, const bool aClampLethalHealth) noexcept
{
    if (!aClampLethalHealth)
        return acValues;

    ActorValues sanitized = acValues;
    const auto it = sanitized.ActorValuesList.find(ActorValueInfo::kHealth);
    if (it != sanitized.ActorValuesList.end() && it->second <= 0.f)
        sanitized.ActorValuesList[ActorValueInfo::kHealth] = 1.f;
    return sanitized;
}
} // namespace

void CharacterService::ReconcileActorData(
    const entt::entity aEntity, Actor* apActor, const uint32_t aOwnershipEpoch, const ActorData& acActorData, const bool aApplyInventory, const bool aIsLocalOwner) noexcept
{
    WaitingFor3D* pWaitingFor3D = m_world.try_get<WaitingFor3D>(aEntity);
    if (!pWaitingFor3D && !aIsLocalOwner && apActor)
    {
        const bool cHas3DForDefer = apActor->GetNiNode() != nullptr;
        const bool cPendingLeveledConform = m_pendingLeveledConforms.find(apActor->formID) != m_pendingLeveledConforms.end();
        const bool cHasProcess = apActor->currentProcess != nullptr;
        const int8_t cProcessLevel = cHasProcess ? apActor->currentProcess->movementType : -1;
        const bool cHasMiddleProcess = cHasProcess && apActor->currentProcess->middleProcess != nullptr;
        const bool cHasReadyGraph = apActor->animationGraphHolder.IsReady();
        const bool cCorpseReadyToKill = ActorNativeGuard::IsRemoteCorpseReadyToKill(
            cHas3DForDefer, cHasProcess, cProcessLevel, cHasMiddleProcess, cHasReadyGraph, cPendingLeveledConform);
        if (ActorNativeGuard::ShouldDeferRemoteReconcileToWaitingFor3D(
                aIsLocalOwner, cHas3DForDefer, acActorData.IsDead, apActor->IsDead(), cCorpseReadyToKill, cPendingLeveledConform))
        {
            const auto* pRemote = m_world.try_get<RemoteComponent>(aEntity);
            if (!pRemote || pRemote->OwnershipEpoch != aOwnershipEpoch)
                return;

            CharacterSpawnRequest pending;
            pending.ServerId = pRemote->Id;
            pending.OwnershipEpoch = aOwnershipEpoch;
            // Assignment supplies values and inventory. Factions stay native until a faction update arrives.
            pWaitingFor3D = &m_world.emplace<WaitingFor3D>(aEntity, pending, false);
        }
    }

    if (pWaitingFor3D)
    {
        if (pWaitingFor3D->SpawnRequest.OwnershipEpoch != aOwnershipEpoch)
        {
            pWaitingFor3D->DeferredEquipment.clear();
            pWaitingFor3D->DeferredEquipmentOverflowed = false;
            pWaitingFor3D->CorpseReadyWaitMs = 0.0;
        }

        pWaitingFor3D->SpawnRequest.InitialActorValues = acActorData.InitialActorValues;
        pWaitingFor3D->SpawnRequest.InventoryContent = acActorData.InitialInventory;
        pWaitingFor3D->SpawnRequest.IsDead = acActorData.IsDead;
        pWaitingFor3D->SpawnRequest.IsWeaponDrawn = acActorData.IsWeaponDrawn;
        pWaitingFor3D->SpawnRequest.OwnershipEpoch = aOwnershipEpoch;
        pWaitingFor3D->MarkSnapshotChanged();
    }

    if (!apActor)
        return;

    // STAB-029/030/031 instrumentation: the actor state seen at every reconciliation (spawn, ownership transfer),
    // so a seated/lying/unequipped actor can be matched to the exact step. No engine call beyond existing wrappers.
    const bool cHas3D = apActor->GetNiNode() != nullptr;
    spdlog::info(
        "[ActorState] {:X} epoch {} owner {} dead {} (server {}) weaponDrawn {} (server {}) has3D {} cell {:X} reconciliation {} waitingFor3D {} serverInventory {} entries",
        apActor->formID, aOwnershipEpoch, aIsLocalOwner, apActor->IsDead(), acActorData.IsDead, apActor->actorState.IsWeaponDrawn(), acActorData.IsWeaponDrawn,
        cHas3D, apActor->parentCell ? apActor->parentCell->formID : 0u, static_cast<int>(apActor->GetExtension()->Reconciliation),
        pWaitingFor3D != nullptr, acActorData.InitialInventory.Entries.size());

    // For remote actors still waiting on 3D, WaitingFor3D already absorbed the canonical state above.
    // Do not fall through and call SetActorValues(kHealth <= 0) or Kill() without 3D (skips Havok ragdoll).
    if (!aIsLocalOwner && pWaitingFor3D)
        return;

    const auto cBinding = ReconciliationBinding::Capture(m_world, aEntity, aOwnershipEpoch);
    if (!cBinding || cBinding->Resolve(m_world) != apActor)
        return;

    GamePtr<Actor> actorRef(apActor);
    const uint32_t cActorFormId = apActor->formID;
    const auto cDeathOrder = ActorNativeGuard::GetDeathReconcileOrder(apActor->IsDead(), acActorData.IsDead, aIsLocalOwner);

    if (cDeathOrder == ActorNativeGuard::DeathReconcileOrder::RespawnFirst)
    {
        // Respawn() calls Resurrect()+Reset(), which wipes inventory and equipment: always run it BEFORE SetActorInventory.
        LogActorLifecycle("respawn_to_match", cActorFormId, kLifecycleUnknown, aOwnershipEpoch, 0u);
        spdlog::info("Respawning actor {:X} to match server state", cActorFormId);
        apActor->Respawn();
        apActor = cBinding->Resolve(m_world);
        if (apActor != *actorRef)
            return;
    }
    else if (apActor->IsDead() && !acActorData.IsDead && aIsLocalOwner)
    {
        // Respawn resets the reference, which re-rolls leveled actors and reloads their 3D. The owner would
        // rediscover it as a new actor, so keep the local death and let the death state sync report it.
        spdlog::warn("Keeping actor {:X} dead although the server has it alive", cActorFormId);
    }

    // Clamp lethal health before SetActorInventory/Kill() so ForceActorValue cannot invoke KillImpl prematurely,
    // and never push a remote essential NPC or remote player to <= 0 HP via ForceActorValue (#645).
    const bool cDeferLethalHealthToKill = cDeathOrder == ActorNativeGuard::DeathReconcileOrder::KillAfter;
    // EVB-REV-CMB-01 F2: a non-owner never applies the server's lethal health mirror to a living copy (AUD-CMB-01).
    const bool cProtectRemoteZeroHealth = !aIsLocalOwner && !apActor->IsDead() &&
        ActorNativeGuard::ShouldClampNonOwnerLethalHealth(acActorData.IsDead, apActor->IsDead());
    apActor->SetActorValues(SanitizeActorValuesBeforeKill(acActorData.InitialActorValues, cDeferLethalHealthToKill || cProtectRemoteZeroHealth));
    apActor = cBinding->Resolve(m_world);
    if (apActor != *actorRef)
        return;

    if (aApplyInventory)
    {
        const Inventory currentInventory = apActor->GetActorInventory();
        if (cBinding->Resolve(m_world) != *actorRef)
            return;
        if (!currentInventory.MatchesSnapshot(acActorData.InitialInventory) ||
            currentInventory.CurrentMagicEquipment != acActorData.InitialInventory.CurrentMagicEquipment)
        {
            apActor->SetActorInventory(acActorData.InitialInventory);
            apActor = cBinding->Resolve(m_world);
            if (apActor != *actorRef)
                return;
        }
    }

    if (cDeathOrder == ActorNativeGuard::DeathReconcileOrder::KillAfter && !apActor->IsDead())
    {
        LogActorLifecycle("kill_to_match", cActorFormId, kLifecycleUnknown, aOwnershipEpoch, aIsLocalOwner ? 1u : 0u);
        spdlog::info("Killing actor {:X} to match server state, local owner: {}", cActorFormId, aIsLocalOwner);
        apActor->Kill();
        apActor = cBinding->Resolve(m_world);
        if (apActor != *actorRef)
            return;
    }

    if (!ActorNativeGuard::ShouldApplyWeaponDraw(apActor->IsDead(), acActorData.IsDead))
    {
        m_weaponDrawUpdates.erase(apActor->formID);
        return;
    }

    if (aIsLocalOwner)
    {
        // A remote draw correction may still be queued when an ownership grant arrives.
        m_weaponDrawUpdates.erase(apActor->formID);

        if (apActor->actorState.IsWeaponDrawn() != acActorData.IsWeaponDrawn)
            apActor->SetWeaponDrawnEx(acActorData.IsWeaponDrawn);
    }
    else
        m_weaponDrawUpdates[apActor->formID] = {acActorData.IsWeaponDrawn};
}

bool CharacterService::RequestOwnership(const uint32_t aFormId, const uint32_t aServerId, const entt::entity aEntity) const noexcept
{
    Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId));
    if (!pActor)
    {
        spdlog::warn("Cannot request ownership of actor {:X} because its form {:X} is unavailable", aServerId, aFormId);
        return false;
    }

    ActorExtension* pExtension = pActor->GetExtension();
    if (pExtension->IsRemotePlayer())
    {
        spdlog::warn("Cannot request ownership of remote player actor {:X}", aServerId);
        return false;
    }

    if (pActor->IsPlayerSummon())
    {
        spdlog::warn("Cannot request ownership of remote player summon {:X}", aServerId);
        return false;
    }

    const auto* pRemoteComponent = m_world.try_get<RemoteComponent>(aEntity);
    if (!pRemoteComponent || pRemoteComponent->Id != aServerId || pRemoteComponent->OwnershipEpoch == 0)
        return false;

    RequestOwnershipClaim request;
    request.ServerId = aServerId;
    request.ExpectedOwnershipEpoch = pRemoteComponent->OwnershipEpoch;

    if (!m_transport.Send(request))
        return false;

    return true;
}

namespace
{
const QuestEntityRegistry::PilotAlias* FindLocalPilotAlias(const Actor* apActor) noexcept
{
    for (const auto& alias : QuestEntityRegistry::kPilotAliases)
    {
        auto* pQuest = Cast<TESQuest>(TESForm::GetById(alias.QuestFormId));
        if (pQuest && pQuest->GetAliasedRef(alias.AliasId) == apActor)
            return &alias;
    }
    return nullptr;
}
}

void CharacterService::DeleteTempActor(const uint32_t aFormId) noexcept
{
    Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId));
    if (pActor && ((pActor->formID & 0xFF000000) == 0xFF000000))
    {
        pActor->Delete();
        spdlog::info("\tDeleted actor {:X}", aFormId);
    }
}

void CharacterService::OnActorAdded(const ActorAddedEvent& acEvent) noexcept
{
    Actor* pActor = Cast<Actor>(TESForm::GetById(acEvent.FormId));
    if (!pActor)
    {
        spdlog::warn("{}: actor form {:X} not found.", __FUNCTION__, acEvent.FormId);
        return;
    }

    if (acEvent.FormId == 0x14)
    {
        if (auto* pExtension = pActor->GetExtension())
            pExtension->SetPlayer(true);
    }

    entt::entity entity;

    const auto view = m_world.view<RemoteComponent>();
    auto it = std::find_if(
        std::begin(view), std::end(view),
        [&acEvent, view](entt::entity entity)
        {
            auto& remoteComponent = view.get<RemoteComponent>(entity);
            return remoteComponent.CachedRefId == acEvent.FormId;
        });

    if (it != std::end(view) && !m_world.all_of<FormIdComponent>(*it))
    {
        // EVB-REV-BUG05-01 F1-R2-1 / F1-R3-1: a temporary id is only trusted when one pending entity claims our own
        // remote actor; otherwise every pending claim is released at once.
        const auto* pClaimedExtension = pActor->GetExtension();
        const bool cIsRemote = pClaimedExtension && pClaimedExtension->IsRemote();
        auto pendingView = m_world.view<RemoteComponent>(entt::exclude<FormIdComponent>);
        const auto cDecision = ActorNativeGuard::ResolveCachedClaims(
            pendingView, [&pendingView](const entt::entity aClaim) -> uint32_t& { return pendingView.get<RemoteComponent>(aClaim).CachedRefId; },
            acEvent.FormId, ActorNativeGuard::IsTemporaryReferenceId(acEvent.FormId), cIsRemote);
        if (cDecision != ActorNativeGuard::CachedActorBinding::Bind)
        {
            spdlog::warn("Released the pending claims on actor {:X} (remote: {}); it is not provably theirs", acEvent.FormId, cIsRemote);
            if (cDecision == ActorNativeGuard::CachedActorBinding::ReleaseAndDelete)
            {
                CharacterService::DeleteTempActor(acEvent.FormId);
                return;
            }
            it = std::end(view);
        }
    }

    if (it != std::end(view))
    {
        if (auto* pExtension = pActor->GetExtension())
            pExtension->SetRemote(true);

        entity = *it;
    }
    else
        entity = m_world.create();

    m_world.emplace_or_replace<FormIdComponent>(entity, acEvent.FormId);
    m_world.emplace_or_replace<EarlyAnimationBufferComponent>(entity);

    ProcessNewEntity(entity);
}

void CharacterService::OnActorRemoved(const ActorRemovedEvent& acEvent) noexcept
{
    if (auto* pActor = Cast<Actor>(TESForm::GetById(acEvent.FormId)))
        pActor->GetExtension()->Reconciliation = ActorExtension::ReconciliationStage::None;

    m_pendingLeveledConforms.erase(acEvent.FormId);
    ActorLatestAction::Erase(acEvent.FormId);

    auto view = m_world.view<FormIdComponent>();
    const auto entityIt = std::find_if(view.begin(), view.end(), [view, formId = acEvent.FormId](auto aEntity) { return view.get<FormIdComponent>(aEntity).Id == formId; });

    if (entityIt == view.end())
    {
        spdlog::error("Actor to remove not found in form ids map {:X}", acEvent.FormId);
        return;
    }

    const auto cId = *entityIt;
    const uint32_t cFormId = view.get<FormIdComponent>(cId).Id;
    CancelServerAssignment(cId, cFormId);

    if (m_world.valid(cId))
    {
        m_world.remove<EarlyAnimationBufferComponent>(cId);

        if (m_world.all_of<FormIdComponent>(cId))
            m_world.remove<FormIdComponent>(cId);

        if (m_world.orphan(cId))
            m_world.destroy(cId);
    }

    LogActorLifecycle("removed", acEvent.FormId, kLifecycleUnknown, kLifecycleUnknown, kLifecycleUnknown);
    spdlog::info("Actor removed, form id: {:X}", acEvent.FormId);
}

void CharacterService::OnUpdate(const UpdateEvent& acUpdateEvent) noexcept
{
    RunSpawnUpdates();
    RunLocalUpdates();
    RunFactionsUpdates();
    RunPendingOwnershipDeclines();
    RunRemoteUpdates(acUpdateEvent);
    RunExperienceUpdates();
    ApplyCachedWeaponDraws(acUpdateEvent);
    ProcessLeveledConforms();
}

void CharacterService::OnConnected(const ConnectedEvent& acConnectedEvent) const noexcept
{
    // Go through all the forms that were previously detected
    auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
    Vector<entt::entity> entities(view.begin(), view.end());

    for (auto entity : entities)
    {
        auto& formIdComponent = m_world.get<FormIdComponent>(entity);
        // Delete all temporary actors on connect
        if (formIdComponent.Id > 0xFF000000)
        {
            Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
            if (!pActor)
                continue;

            if (!FindLocalPilotAlias(pActor))
            {
                pActor->Delete();
                continue;
            }
        }

        ProcessNewEntity(entity);
    }
}

void CharacterService::OnDisconnected(const DisconnectedEvent& acDisconnectedEvent) noexcept
{
    ActorLatestAction::Clear();

    const auto remoteView = m_world.view<RemoteComponent>();
    const Vector<entt::entity> remoteEntities(remoteView.begin(), remoteView.end());
    for (const auto entity : remoteEntities)
    {
        if (!m_world.valid(entity))
            continue;

        if (const auto* pFormId = m_world.try_get<FormIdComponent>(entity))
        {
            if (auto* pActor = Cast<Actor>(TESForm::GetById(pFormId->Id)))
            {
                if (pActor->GetExtension()->IsRemotePlayer())
                    pActor->Delete();
                else
                    pActor->GetExtension()->SetRemote(false);
            }
        }

        if (!m_world.valid(entity))
            continue;

        DeleteRemoteEntityComponents(entity);
        if (m_world.orphan(entity))
            m_world.destroy(entity);
    }

    m_world.clear<WaitingForAssignmentComponent, LocalComponent>();

    for (const auto& [formId, pickFormId] : m_pendingLeveledConforms)
    {
        if (auto* pActor = Cast<Actor>(TESForm::GetById(formId)))
        {
            auto& stage = pActor->GetExtension()->Reconciliation;
            // Don't leave the actor disabled if we disconnect before re-enabling it.
            if (stage == ActorExtension::ReconciliationStage::WaitingForDisable && !pActor->IsDeleted())
                pActor->EnableImpl();

            stage = ActorExtension::ReconciliationStage::None;
        }
    }

    m_pendingLeveledConforms.clear();
    m_pendingOwnershipDeclines.clear();
    m_weaponDrawUpdates.clear();
}

void CharacterService::OnAssignCharacter(const AssignCharacterResponse& acMessage) noexcept
{
    spdlog::info("Received for cookie {:X}, server id {:X}", acMessage.Cookie, acMessage.ServerId);

    auto view = m_world.view<WaitingForAssignmentComponent>();
    const auto itor = std::find_if(std::begin(view), std::end(view), [view, cookie = acMessage.Cookie](auto entity) { return view.get<WaitingForAssignmentComponent>(entity).Cookie == cookie; });

    if (itor == std::end(view))
    {
        spdlog::warn("Never found requested cookie: {}", acMessage.Cookie);
        return;
    }

    const auto cEntity = *itor;
    const bool isCancelled = view.get<WaitingForAssignmentComponent>(cEntity).Cancelled;

    m_world.remove<WaitingForAssignmentComponent>(cEntity);
#if (!IS_MASTER)
    m_world.remove<ReplayedActionsDebugComponent>(cEntity);
#endif

    if (isCancelled)
    {
        if (acMessage.Owner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);

        if (m_world.valid(cEntity))
            m_world.destroy(cEntity);

        return;
    }

    if (acMessage.OwnershipEpoch == 0)
    {
        spdlog::warn("Ignored assignment for actor {:X} because the server returned an invalid ownership epoch", acMessage.ServerId);
        return;
    }

    const auto formIdComponent = m_world.try_get<FormIdComponent>(cEntity);
    if (!formIdComponent)
    {
        if (acMessage.Owner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);

        if (m_world.valid(cEntity))
            m_world.destroy(cEntity);

        spdlog::warn("Discarded assignment for actor {:X} because the local entity no longer has a form", acMessage.ServerId);
        return;
    }

    Actor* pActor = Cast<Actor>(TESForm::GetById(formIdComponent->Id));
    if (!pActor)
    {
        if (acMessage.Owner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);

        spdlog::warn("Discarded assignment for actor {:X} because form {:X} is unavailable", acMessage.ServerId, formIdComponent->Id);
        m_world.destroy(cEntity);
        return;
    }

    // TODO: how could this possibly trigger?
    // it's kinda interfering with my WaitingFor3D code
    if (acMessage.PlayerId != 0)
        m_world.emplace_or_replace<PlayerComponent>(cEntity, acMessage.PlayerId);

    ActorData actorData{};
    actorData.InitialActorValues = acMessage.AllActorValues;
    actorData.InitialInventory = acMessage.CurrentInventory;
    actorData.IsDead = acMessage.IsDead;
    actorData.IsWeaponDrawn = acMessage.IsWeaponDrawn;

    if (acMessage.Owner)
    {
        spdlog::info("Received local actor, form id: {:X}", pActor->formID);
        Lifecycle::Recorder::Get().Record(Lifecycle::Event::LocalActorAssigned, Lifecycle::Phase::Point, acMessage.ServerId, pActor->formID, acMessage.OwnershipEpoch, 0);

        // We are the authority, and the server's data is only an echo of our own request snapshot, which can already be stale.
        // Applying it would e.g. Respawn() (Resurrect + Reset) an actor that was killed while the request was in flight,
        // which re-rolls leveled temporary actors, removes them, and makes them get rediscovered as new entities endlessly.
        // Any local change since the request (e.g. death) is picked up by the usual LocalComponent diffing instead.
        if (pActor->IsDead() != acMessage.IsDead)
            spdlog::info("Local actor {:X} death state changed while its assignment was in flight (server: {}, local: {}), keeping local state", pActor->formID, acMessage.IsDead, pActor->IsDead());

        m_weaponDrawUpdates.erase(pActor->formID);

        // Enforce strict LocalComponent vs RemoteComponent mutual exclusion (#214) while preserving PlayerComponent.
        m_world.remove<FaceGenComponent, InterpolationComponent, RemoteAnimationComponent, RemoteComponent, CacheComponent, WaitingFor3D>(cEntity);

        auto& localAnimationComponent = m_world.emplace_or_replace<LocalAnimationComponent>(cEntity);

        if (auto* pEarlyAnimComponent = m_world.try_get<EarlyAnimationBufferComponent>(cEntity))
        {
            for (const auto& action : pEarlyAnimComponent->Actions)
            {
                localAnimationComponent.Append(action);
            }
        }
        m_world.remove<EarlyAnimationBufferComponent>(cEntity);

        auto& localComponent = m_world.emplace_or_replace<LocalComponent>(cEntity, acMessage.ServerId, acMessage.OwnershipEpoch);
        localComponent.IsDead = acMessage.IsDead;
        localComponent.IsWeaponDrawn = acMessage.IsWeaponDrawn;
        pActor->GetExtension()->SetRemote(false);
    }
    else
    {
        spdlog::info("Received remote actor, form id: {:X}, isweapondrawn: {}", pActor->formID, acMessage.IsWeaponDrawn);

        // Enforce strict LocalComponent vs RemoteComponent mutual exclusion (#214).
        m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);
        m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, formIdComponent->Id, acMessage.OwnershipEpoch);

        pActor->GetExtension()->SetRemote(true);

        m_world.remove<EarlyAnimationBufferComponent>(cEntity);
        InterpolationSystem::Setup(m_world, cEntity);
        AnimationSystem::Setup(m_world, cEntity);
        if (!acMessage.IsDead)
            AnimationSystem::AddActionsForReplay(m_world.get<RemoteAnimationComponent>(cEntity), acMessage.ActionsToReplay);

#if (!IS_MASTER)
        m_world.emplace_or_replace<ReplayedActionsDebugComponent>(cEntity, acMessage.ActionsToReplay);
#endif

        GamePtr<Actor> assignedActorRef(pActor);
        const uint32_t cAssignedFormId = pActor->formID;
        auto& bindings = m_world.GetActorBindings();
        const uint32_t cGeneration = bindings.GetGeneration(acMessage.ServerId);
        const uint32_t cSession = bindings.GetSession();
        const auto cResolveAssignedActor = [&]() noexcept -> Actor* {
            if (!m_world.valid(cEntity) || bindings.GetSession() != cSession ||
                !bindings.IsBindingCurrent(acMessage.ServerId, acMessage.OwnershipEpoch, cGeneration) ||
                m_world.all_of<LocalComponent>(cEntity))
                return nullptr;
            const auto* pCurrentForm = m_world.try_get<FormIdComponent>(cEntity);
            const auto* pCurrentRemote = m_world.try_get<RemoteComponent>(cEntity);
            if (!pCurrentForm || pCurrentForm->Id != cAssignedFormId || !pCurrentRemote || pCurrentRemote->Id != acMessage.ServerId)
                return nullptr;
            Actor* pCurrent = Cast<Actor>(TESForm::GetById(cAssignedFormId));
            return pCurrent == *assignedActorRef ? pCurrent : nullptr;
        };

        // The owner's leveled pick rides the assignment response for actors we discovered ourselves.
        // Queue any leveled conform before ReconcileActorData so it defers inventory/death into WaitingFor3D
        // instead of applying them to the pre-swap actor (EVB-REV-BATCH-A-01 F3).
        ApplyLeveledNpcPick(pActor, acMessage.LeveledNpcPickId);

        ReconcileActorData(cEntity, pActor, acMessage.OwnershipEpoch, actorData, true, false);
        pActor = cResolveAssignedActor();
        if (!pActor)
            return;

        // Locally discovered remote actor: if its owner has it in an interior the local player is not in,
        // skip MoveActor to avoid an unload/follower-readd loop that crashes worker-thread 3D loads (bbb4c994).
        const PlayerCharacter* const pPlayer = PlayerCharacter::Get();
        const TESObjectCELL* const pPlayerCell = pPlayer ? pPlayer->parentCell : nullptr;
        const uint32_t cAssignedCellId = !acMessage.WorldSpaceId ? m_world.GetModSystem().GetGameId(acMessage.CellId) : 0u;
        if (ActorNativeGuard::ShouldSkipAssignedRemoteInteriorMove(
                static_cast<bool>(acMessage.WorldSpaceId), pPlayerCell != nullptr, cAssignedCellId, pPlayerCell ? pPlayerCell->formID : 0u))
        {
            spdlog::info(
                __FUNCTION__ ": not moving remote actor {:X} to owner's interior {:X}, the player isn't in it",
                cAssignedFormId, acMessage.CellId.BaseId);
        }
        else if (!MoveActor(pActor, acMessage.WorldSpaceId, acMessage.CellId, acMessage.Position))
            spdlog::warn(__FUNCTION__ ": actor {:X} was not moved to its assigned position", cAssignedFormId);
    }
}

void CharacterService::OnCharacterSpawn(const CharacterSpawnRequest& acMessage) const noexcept
{
    if (acMessage.OwnershipEpoch == 0)
    {
        spdlog::warn("Ignored spawn for actor {:X} because the ownership epoch is invalid", acMessage.ServerId);
        return;
    }

    auto remoteView = m_world.view<RemoteComponent>();
    const auto remoteItor = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.ServerId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });

    if (remoteItor != std::end(remoteView))
    {
        const entt::entity cExisting = *remoteItor;
        const uint32_t cCachedRefId = remoteView.get<RemoteComponent>(cExisting).CachedRefId;
        const auto* pPending = m_world.try_get<WaitingFor3D>(cExisting);
        const bool cHasFormId = m_world.all_of<FormIdComponent>(cExisting);
        const bool cCachedUsable = pPending && !cHasFormId &&
            IsCachedSpawnActorUsableFor(m_world, cExisting, cCachedRefId, Cast<Actor>(TESForm::GetById(cCachedRefId)));
        const bool cPendingNewer =
            pPending && OwnershipEpoch::IsNewer(pPending->SpawnRequest.OwnershipEpoch, acMessage.OwnershipEpoch);
        if (ActorNativeGuard::ShouldRefreshPendingRemoteSpawn(pPending != nullptr, cHasFormId, cCachedUsable, cPendingNewer))
        {
            // EVB-REV-BUG05-01 F2: a pending remote actor that never got a native reference takes the newer spawn.
            spdlog::info(
                "Refreshing pending spawn of server id {:X} after {} failed creation attempts (cached form {:X})",
                acMessage.ServerId, pPending->FailedCreateAttempts, cCachedRefId);
            InitializeRemoteSpawn(cExisting, acMessage, 0);
            return;
        }

        spdlog::warn("Character with remote id {:X} is already spawned.", acMessage.ServerId);
        return;
    }

    Actor* pActor = nullptr;

    std::optional<entt::entity> entity;
    bool createdEntity = false;
    bool createdTempActor = false;

    // Custom forms
    if (acMessage.FormId == GameId{})
    {
        TESNPC* pNpc = nullptr;

        if (acMessage.BaseId != GameId{})
        {
            // Prefer the owner's resolved leveled pick over the lossy template base
            if (acMessage.LeveledNpcPickId != GameId{})
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.LeveledNpcPickId)));

            if (!pNpc)
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.BaseId)));

            if (!pNpc)
            {
                spdlog::error("Failed to retrieve NPC, it will not be spawned, possibly missing mod, base: {:X}:{:X}, form: {:X}:{:X}", acMessage.BaseId.BaseId, acMessage.BaseId.ModId, acMessage.FormId.BaseId, acMessage.FormId.ModId);
                return;
            }

        }

        const PlayerCharacter* pPlayer = PlayerCharacter::Get();
        if (!pPlayer || !pPlayer->parentCell || !pPlayer->parentCell->loadedCellData)
        {
            // Keep the reliable spawn and subsequent updates while the native destination is unavailable.
            InitializeRemoteSpawn(m_world.create(), acMessage, 0);
            return;
        }

        if (pNpc)
            pNpc->Deserialize(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
        else
            pNpc = TESNPC::Create(acMessage.AppearanceBuffer, acMessage.ChangeFlags);

        if (pNpc)
            pActor = Actor::Create(pNpc);

        if (pActor)
        {
            createdTempActor = true;
            entity = m_world.create();
            createdEntity = true;
            if (acMessage.BaseId == GameId{})
                FaceGenSystem::Setup(m_world, *entity, acMessage.FaceTints);
        }
    }
    else
    {
        const uint32_t cActorId = World::Get().GetModSystem().GetGameId(acMessage.FormId);

        auto waitingView = m_world.view<FormIdComponent, WaitingForAssignmentComponent>();
        const auto waitingItor = std::find_if(std::begin(waitingView), std::end(waitingView), [waitingView, cActorId](auto entity) { return waitingView.get<FormIdComponent>(entity).Id == cActorId; });

        if (waitingItor != std::end(waitingView))
        {
            spdlog::info("Character with form id {:X} already has a spawn request in progress.", cActorId);
            return;
        }

        auto* const pForm = TESForm::GetById(cActorId);
        pActor = Cast<Actor>(pForm);

        if (!pActor)
        {
            spdlog::error("Failed to retrieve Actor {:X}, it will not be spawned, possibly missing mod", cActorId);
            spdlog::error("\tForm : {:X}", pForm ? pForm->formID : 0);
            return;
        }

        // Moving an uninitialized reference crashes (e.g. null race); discovery will request its assignment once it loads
        if (pActor->IsStillLoading())
        {
            spdlog::info("Skipped spawn for actor {:X} because it is still loading, server id: {:X}", cActorId, acMessage.ServerId);
            return;
        }

        const auto view = m_world.view<FormIdComponent>();
        const auto itor = std::find_if(std::begin(view), std::end(view), [cActorId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == cActorId; });

        if (itor != std::end(view))
        {
            entity = *itor;
            // Strip local ownership components BEFORE mutating the actor as remote (#214 / EVB-NAT-09).
            m_world.remove<LocalAnimationComponent, LocalComponent, WaitingForAssignmentComponent>(*entity);
        }
        else
        {
            entity = m_world.create();
            createdEntity = true;
        }
    }

    if (!pActor)
    {
        spdlog::error("Actor object {:X} could not be created.", acMessage.ServerId);
        return;
    }

    GamePtr<Actor> actorRef(pActor);
    const uint32_t cSpawnedFormId = pActor->formID;
    const uint32_t cSpawnSession = m_world.GetActorBindings().GetSession();
    const auto cCleanupAbortedSpawn = [&]() noexcept {
        // Delete the temporary actor only while its form id still resolves to it: a reused id belongs to another actor.
        const Actor* pStillSpawned = cSpawnedFormId != 0u ? Cast<Actor>(TESForm::GetById(cSpawnedFormId)) : nullptr;
        const bool cNativeAlive = pStillSpawned && pStillSpawned == *actorRef;
        if (createdTempActor && cNativeAlive)
            CharacterService::DeleteTempActor(cSpawnedFormId);
        if (createdEntity && entity && m_world.valid(*entity))
            m_world.destroy(*entity);

        // BUG-05: the server sends this reliable spawn once per relevance change. Dropping it left a remote player
        // invisible until it changed cells again, so a temporary actor lost here is created later by RunSpawnUpdates.
        auto boundView = m_world.view<RemoteComponent>();
        const bool cServerIdBound = std::any_of(std::begin(boundView), std::end(boundView), [&](const entt::entity aBound) {
            return boundView.get<RemoteComponent>(aBound).Id == acMessage.ServerId;
        });
        const bool cDefer = ActorNativeGuard::ShouldDeferLostRemoteSpawn(
            createdTempActor, m_world.GetActorBindings().GetSession() == cSpawnSession, cServerIdBound);
        const PlayerCharacter* pLocalPlayer = PlayerCharacter::Get();
        spdlog::warn(
            "Remote spawn of server id {:X} (player: {}) lost its native actor {:X} ({}); {}. Target ({:.0f}, {:.0f}, {:.0f}) cell "
            "{:X}:{:X}, local player cell {:X}",
            acMessage.ServerId, acMessage.IsPlayer, cSpawnedFormId,
            cNativeAlive ? "binding changed" : (pStillSpawned ? "form id reused" : "reference gone"),
            cDefer ? "deferring creation to the loaded area" : "dropped", acMessage.Position.x, acMessage.Position.y,
            acMessage.Position.z, acMessage.CellId.BaseId, acMessage.CellId.ModId,
            pLocalPlayer && pLocalPlayer->parentCell ? pLocalPlayer->parentCell->formID : 0u);
        if (cDefer)
            InitializeRemoteSpawn(m_world.create(), acMessage, 0);
    };
    const auto cResolveSpawnedActor = [&]() noexcept -> Actor* {
        if (!m_world.valid(*entity))
            return nullptr;
        Actor* pCurrent = Cast<Actor>(TESForm::GetById(cSpawnedFormId));
        return pCurrent == *actorRef ? pCurrent : nullptr;
    };

    LogActorLifecycle("spawn_request", cSpawnedFormId, acMessage.ServerId, acMessage.OwnershipEpoch, acMessage.PlayerId);
    spdlog::info("CharacterSpawnRequest, server id: {:X}, form id: {:X}, dead: {}", acMessage.ServerId, pActor->formID, acMessage.IsDead);

    // Pending reconciliation re-enables the actor after applying the owner's pick.
    if (pActor->IsDisabled() && pActor->GetExtension()->Reconciliation != ActorExtension::ReconciliationStage::WaitingForDisable)
    {
        spdlog::warn("Disabled actor is being re-enabled: {:X}", cSpawnedFormId);
        pActor->EnableImpl();
        pActor = cResolveSpawnedActor();
        if (!pActor)
        {
            cCleanupAbortedSpawn();
            return;
        }
    }

    pActor->GetExtension()->SetRemote(true);

    pActor->rotation.x = acMessage.Rotation.x;
    pActor->rotation.z = acMessage.Rotation.y;
    if (PlayerCharacter* pPlayer = PlayerCharacter::Get();
        pPlayer && pPlayer->parentCell && pPlayer->parentCell->loadedCellData)
    {
        const float cDx = acMessage.Position.x - pActor->position.x;
        const float cDy = acMessage.Position.y - pActor->position.y;
        const float cDz = acMessage.Position.z - pActor->position.z;
        const float cDistSq = cDx * cDx + cDy * cDy + cDz * cDz;
        if (!ActorNativeGuard::ShouldSkipRedundantSameCellMoveTo(
                pActor->parentCell == pPlayer->parentCell, pActor->GetNiNode() != nullptr,
                pActor->actorState.GetSitSleepState(), cDistSq))
        {
            pActor->MoveTo(pPlayer->parentCell, acMessage.Position);
            pActor = cResolveSpawnedActor();
            if (!pActor)
            {
                cCleanupAbortedSpawn();
                return;
            }
        }
    }
    if (createdTempActor && ConsumeLostSpawnFault())
    {
        cCleanupAbortedSpawn();
        return;
    }
    // Clamp lethal health until WaitingFor3D observes loaded 3D, protect remote essential/player actors (#645), and never
    // apply the server's lethal mirror to a living remote copy (AUD-CMB-01, EVB-REV-CMB-01 F2).
    const bool cClampSpawnHealth = acMessage.IsDead || pActor->GetNiNode() == nullptr || acMessage.IsPlayer || pActor->IsEssentialEx() ||
        ActorNativeGuard::ShouldClampNonOwnerLethalHealth(acMessage.IsDead, pActor->IsDead());
    pActor->SetActorValues(SanitizeActorValuesBeforeKill(acMessage.InitialActorValues, cClampSpawnHealth));
    pActor = cResolveSpawnedActor();
    if (!pActor)
    {
        cCleanupAbortedSpawn();
        return;
    }

    pActor->GetExtension()->SetPlayer(acMessage.IsPlayer);
    if (acMessage.IsPlayer)
    {
        pActor->SetIgnoreFriendlyHit(true);
        pActor->SetPlayerRespawnMode();
        m_world.emplace_or_replace<PlayerComponent>(*entity, acMessage.PlayerId);
    }

    // Defer Kill()/Respawn() to WaitingFor3D: 1.7.104.0 Actor::KillImpl skips Havok ragdoll if Get3D() == nullptr,
    // which would leave dead remote actors standing upright with "[E] Search".
    if (!acMessage.IsDead && pActor->IsDead() && !ActorNativeGuard::ShouldDeferKillUntil3D(pActor->GetNiNode() != nullptr))
    {
        pActor->Respawn();
        pActor = cResolveSpawnedActor();
        if (!pActor)
        {
            cCleanupAbortedSpawn();
            return;
        }
    }

    spdlog::info("Spawn Request Is summon {}", acMessage.IsPlayerSummon);

    if (acMessage.IsPlayerSummon)
    {
        if (PlayerCharacter* pPlayer = PlayerCharacter::Get())
            pActor->SetCommandingActor(pPlayer->GetHandle());
    }

    // Static references arrive with their own locally rolled leveled pick; conform to the owner's.
    if (acMessage.FormId != GameId{})
    {
        if (Actor* pCurrent = cResolveSpawnedActor())
            ApplyLeveledNpcPick(pCurrent, acMessage.LeveledNpcPickId);
    }

    if (cResolveSpawnedActor())
        InitializeRemoteSpawn(*entity, acMessage, cSpawnedFormId);
    else
        cCleanupAbortedSpawn();
}

void CharacterService::InitializeRemoteSpawn(
    const entt::entity aEntity, const CharacterSpawnRequest& acMessage, const uint32_t aCachedFormId) const noexcept
{
    // A reused entity must leave the local simulation before joining the remote one.
    m_world.remove<LocalAnimationComponent, LocalComponent, WaitingForAssignmentComponent>(aEntity);
    m_world.emplace_or_replace<RemoteComponent>(aEntity, acMessage.ServerId, aCachedFormId, acMessage.OwnershipEpoch);

    auto& interpolationComponent = InterpolationSystem::Setup(m_world, aEntity);
    interpolationComponent.Position = acMessage.Position;

    AnimationSystem::Setup(m_world, aEntity);
    m_world.emplace_or_replace<WaitingFor3D>(aEntity, acMessage);

    auto& remoteAnimationComponent = m_world.get<RemoteAnimationComponent>(aEntity);

    if (!acMessage.IsDead)
        AnimationSystem::AddActionsForReplay(remoteAnimationComponent, acMessage.ActionsToReplay);

#if (!IS_MASTER)
    m_world.emplace_or_replace<ReplayedActionsDebugComponent>(aEntity, acMessage.ActionsToReplay);
#endif
}

void CharacterService::OnReferencesMoveRequest(const ServerReferencesMoveRequest& acMessage) const noexcept
{
    // When it came off the network, not when this frame got to it. Otherwise a long frame on our side would look like
    // network jitter and make every remote actor play further behind for seconds.
    const double cArrivalTime = m_transport.GetMessageReceiveTime();

    auto view = m_world.view<RemoteComponent, InterpolationComponent>();
    const bool cRequireEpoch = (m_transport.GetCapabilities() & kCapMovementOwnershipEpoch) != 0;

    for (const auto& [serverId, movement] : acMessage.Updates)
    {
        auto itor = std::find_if(std::begin(view), std::end(view), [serverId = serverId, view](entt::entity entity) { return view.get<RemoteComponent>(entity).Id == serverId; });

        if (itor == std::end(view))
            continue;

        const uint32_t cEpoch = view.get<RemoteComponent>(*itor).OwnershipEpoch;
        const auto epoch = acMessage.OwnershipEpochs.find(serverId);
        if (epoch == acMessage.OwnershipEpochs.end() ? cRequireEpoch : (epoch->second == 0 || epoch->second != cEpoch))
            continue;

        if (auto* pWaiting = m_world.try_get<WaitingFor3D>(*itor))
        {
            if (movement.WorldSpaceId != GameId{})
                pWaiting->LastKnownWorldSpaceId = movement.WorldSpaceId;
            if (movement.CellId != GameId{})
                pWaiting->LastKnownCellId = movement.CellId;
        }

        auto& interpolationComponent = view.get<InterpolationComponent>(*itor);

        InterpolationComponent::TimePoint point;
        point.Tick = acMessage.Tick;
        point.Position = movement.Position;
        point.Rotation = {movement.Rotation.x, 0.f, movement.Rotation.y};
        point.Variables = movement.Variables;
        point.Direction = movement.Direction;

        InterpolationSystem::AddPoint(interpolationComponent, std::move(point), cArrivalTime);
    }
}

void CharacterService::OnNotifyActionEvents(const NotifyActionEvents& acMessage) const noexcept
{
    auto view = m_world.view<RemoteComponent, RemoteAnimationComponent>();

    for (const auto& [serverId, actions] : acMessage.Actions)
    {
        auto itor = std::find_if(std::begin(view), std::end(view), [serverId = serverId, view](entt::entity entity) { return view.get<RemoteComponent>(entity).Id == serverId; });

        if (itor == std::end(view))
            continue;

        auto& animationComponent = view.get<RemoteAnimationComponent>(*itor);

        // Played once the actor's playback clock reaches their tick, in step with its movement
        for (const auto& action : actions)
        {
            animationComponent.TimePoints.push_back(action);
        }
    }
}

void CharacterService::OnActionEvent(const ActionEvent& acActionEvent) const noexcept
{
    auto view = m_world.view<LocalAnimationComponent, FormIdComponent>();
    const auto itor = std::find_if(std::begin(view), std::end(view), [id = acActionEvent.ActorId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (itor != std::end(view))
    {
        auto& localComponent = view.get<LocalAnimationComponent>(*itor);

        localComponent.Append(acActionEvent);
    }
    else if (m_transport.IsOnline())
    {
        // A `LocalAnimationComponent` is not attached yet, but the actor already exists and is running animations

        auto view = m_world.view<FormIdComponent, EarlyAnimationBufferComponent>();
        const auto itor = std::find_if(std::begin(view), std::end(view), [id = acActionEvent.ActorId, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

        if (itor != std::end(view))
        {
            view.get<EarlyAnimationBufferComponent>(*itor).Actions.push_back(acActionEvent);
        }
    }
}

void CharacterService::OnFactionsChanges(const NotifyFactionsChanges& acEvent) const noexcept
{
    auto view = m_world.view<RemoteComponent>();

    for (const auto& [id, factions] : acEvent.Changes)
    {
        const auto itor = std::find_if(std::begin(view), std::end(view), [id = id, view](entt::entity entity) { return view.get<RemoteComponent>(entity).Id == id; });

        if (itor != std::end(view))
        {
            if (auto* pWaiting = m_world.try_get<WaitingFor3D>(*itor))
            {
                pWaiting->SpawnRequest.FactionsContent = factions;
                pWaiting->HasFactions = true;
                pWaiting->MarkSnapshotChanged();
                continue;
            }

            const auto* pForm = m_world.try_get<FormIdComponent>(*itor);
            auto* pCache = m_world.try_get<CacheComponent>(*itor);
            if (!pForm || !pCache)
                continue;
            Actor* pActor = Cast<Actor>(TESForm::GetById(pForm->Id));
            if (!pActor)
                continue;

            pCache->FactionsContent = factions;
            pActor->SetFactions(factions);
        }
    }
}

void CharacterService::OnOwnershipTransfer(const NotifyOwnershipTransfer& acMessage) noexcept
{
    if (acMessage.OwnershipEpoch == 0)
    {
        spdlog::warn("Ignored ownership update for actor {:X} because the epoch is invalid", acMessage.ServerId);
        return;
    }

    auto entity = Utils::FindEntityByServerId(acMessage.ServerId);
    if (entity && !m_world.any_of<LocalComponent, RemoteComponent>(*entity))
        entity.reset();

    uint32_t currentEpoch = 0;
    if (entity)
    {
        if (const auto* pLocalComponent = m_world.try_get<LocalComponent>(*entity))
            currentEpoch = pLocalComponent->OwnershipEpoch;
        else if (const auto* pRemoteComponent = m_world.try_get<RemoteComponent>(*entity))
            currentEpoch = pRemoteComponent->OwnershipEpoch;
    }

    if (!OwnershipEpoch::IsNewer(acMessage.OwnershipEpoch, currentEpoch))
    {
        spdlog::debug("Ignored stale ownership update for actor {:X} at epoch {}; current epoch is {}", acMessage.ServerId, acMessage.OwnershipEpoch, currentEpoch);
        return;
    }

    const bool isLocalOwner = acMessage.OwnerPlayerId == m_transport.GetLocalPlayerId();
    if (!entity)
    {
        // A transfer does not contain enough form data to recreate an unknown actor. Decline so the server can try another loaded client.
        if (isLocalOwner)
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);
        else
            spdlog::debug("Ignored ownership update for unknown actor {:X} at epoch {}", acMessage.ServerId, acMessage.OwnershipEpoch);
        return;
    }

    const entt::entity cEntity = *entity;
    const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(cEntity);
    Actor* pActor = pFormIdComponent ? Cast<Actor>(TESForm::GetById(pFormIdComponent->Id)) : nullptr;

    // Preserve the accepted epoch's pick for actors that still need to be created.
    if (auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(cEntity))
        pWaitingFor3D->SpawnRequest.LeveledNpcPickId = acMessage.LeveledNpcPickId;

    if (isLocalOwner)
    {
        if (!pFormIdComponent || !pActor || !pActor->GetNiNode())
        {
            uint32_t cachedRefId = pFormIdComponent ? pFormIdComponent->Id : 0;
            if (const auto* pRemoteComponent = m_world.try_get<RemoteComponent>(cEntity))
                cachedRefId = pRemoteComponent->CachedRefId;

            if (pActor)
                pActor->GetExtension()->SetRemote(true);

            m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);
            if (m_world.all_of<RemoteComponent>(cEntity))
            {
                bool epochChanged = false;
                m_world.patch<RemoteComponent>(cEntity, [&](RemoteComponent& aRemote) {
                    if (aRemote.OwnershipEpoch != acMessage.OwnershipEpoch)
                    {
                        epochChanged = true;
                        aRemote.EquipmentRecoveryEpoch = 0;
                        aRemote.EquipmentRecoveryCookie = 0;
                        aRemote.EquipmentRecoveryAttempts = 0;
                        aRemote.EquipmentRecoveryDeadline = {};
                        aRemote.InventoryBinding = InventoryBindingState{};
                    }
                    aRemote.OwnershipEpoch = acMessage.OwnershipEpoch;
                });
                if (epochChanged)
                {
                    if (const auto* pOldInterpolation = m_world.try_get<InterpolationComponent>(cEntity))
                    {
                        const glm::vec3 cPosition = pOldInterpolation->Position;
                        InterpolationSystem::Setup(m_world, cEntity).Position = cPosition;
                    }
                }
            }
            else if (cachedRefId != 0)
                m_world.emplace<RemoteComponent>(cEntity, acMessage.ServerId, cachedRefId, acMessage.OwnershipEpoch);

            ReconcileActorData(cEntity, nullptr, acMessage.OwnershipEpoch, acMessage.CurrentActorData, false, false);
            spdlog::warn("Declined ownership of actor {:X} at epoch {} because the actor is not ready", acMessage.ServerId, acMessage.OwnershipEpoch);
            Lifecycle::Recorder::Get().Record(Lifecycle::Event::OwnershipDeclined, Lifecycle::Phase::Point, acMessage.ServerId, kLifecycleUnknown, acMessage.OwnershipEpoch, 0);
            DeclineOwnership(acMessage.ServerId, acMessage.OwnershipEpoch);
            return;
        }

        // Reconcile while hooks still treat the actor as remote/non-authoritative.
        pActor->GetExtension()->SetRemote(true);
        m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);
        m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, pFormIdComponent->Id, acMessage.OwnershipEpoch);

        const auto cBinding = ReconciliationBinding::Capture(m_world, cEntity, acMessage.OwnershipEpoch);
        if (!cBinding || cBinding->Resolve(m_world) != pActor)
            return;

        GamePtr<Actor> actorRef(pActor);
        ReconcileActorData(cEntity, pActor, acMessage.OwnershipEpoch, acMessage.CurrentActorData, true, true);
        pActor = cBinding->Resolve(m_world);
        if (pActor != *actorRef)
            return;
        ApplyLeveledNpcPick(pActor, acMessage.LeveledNpcPickId);
        pActor = cBinding->Resolve(m_world);
        if (pActor != *actorRef)
            return;

        DeleteRemoteEntityComponents(cEntity);
        CacheSystem::Setup(m_world, cEntity, pActor);
        m_world.emplace_or_replace<LocalAnimationComponent>(cEntity);
        auto& localComponent = m_world.emplace_or_replace<LocalComponent>(cEntity, acMessage.ServerId, acMessage.OwnershipEpoch);
        localComponent.IsDead = acMessage.CurrentActorData.IsDead;
        localComponent.IsWeaponDrawn = acMessage.CurrentActorData.IsWeaponDrawn;

        // LocalComponent is installed only after canonical reconciliation is complete.
        pActor->GetExtension()->SetRemote(false);
        LogActorLifecycle("ownership_gained", pActor->formID, acMessage.ServerId, acMessage.OwnershipEpoch, kLifecycleUnknown);
        spdlog::info("Gained ownership of actor {:X} at epoch {}", acMessage.ServerId, acMessage.OwnershipEpoch);
        return;
    }

    if (pActor)
        pActor->GetExtension()->SetRemote(true);

    m_world.remove<LocalAnimationComponent, LocalComponent>(cEntity);

    if (pFormIdComponent)
    {
        m_world.emplace_or_replace<RemoteComponent>(cEntity, acMessage.ServerId, pFormIdComponent->Id, acMessage.OwnershipEpoch);

        // The new owner carries on from its own, older view of the actor and stamps snapshots with its own clock, so the
        // previous owner's snapshots and timing estimates would only drag the actor back. Start over from where it is now.
        const auto* pOldInterpolationComponent = m_world.try_get<InterpolationComponent>(cEntity);
        const glm::vec3 cPosition = pActor ? pActor->position : (pOldInterpolationComponent ? pOldInterpolationComponent->Position : glm::vec3{});
        InterpolationSystem::Setup(m_world, cEntity).Position = cPosition;

        if (!m_world.all_of<RemoteAnimationComponent>(cEntity))
            AnimationSystem::Setup(m_world, cEntity);
    }
    else if (m_world.all_of<RemoteComponent>(cEntity))
    {
        bool epochChanged = false;
        m_world.patch<RemoteComponent>(cEntity, [&](RemoteComponent& aRemote) {
            if (aRemote.OwnershipEpoch != acMessage.OwnershipEpoch)
            {
                epochChanged = true;
                aRemote.EquipmentRecoveryEpoch = 0;
                aRemote.EquipmentRecoveryCookie = 0;
                aRemote.EquipmentRecoveryAttempts = 0;
                aRemote.EquipmentRecoveryDeadline = {};
                aRemote.InventoryBinding = InventoryBindingState{};
            }
            aRemote.OwnershipEpoch = acMessage.OwnershipEpoch;
        });
        if (epochChanged)
        {
            if (const auto* pOldInterpolation = m_world.try_get<InterpolationComponent>(cEntity))
            {
                const glm::vec3 cPosition = pOldInterpolation->Position;
                InterpolationSystem::Setup(m_world, cEntity).Position = cPosition;
            }
        }
    }

    const auto cRemoteBinding = pActor ? ReconciliationBinding::Capture(m_world, cEntity, acMessage.OwnershipEpoch) : std::nullopt;
    GamePtr<Actor> remoteActorRef(pActor);
    if (pActor)
        ApplyLeveledNpcPick(pActor, acMessage.LeveledNpcPickId);
    ReconcileActorData(cEntity, pActor, acMessage.OwnershipEpoch, acMessage.CurrentActorData, pActor && pActor->GetNiNode(), false);
    pActor = cRemoteBinding ? cRemoteBinding->Resolve(m_world) : nullptr;
    if (!pActor || pActor != *remoteActorRef)
        pActor = nullptr;

    LogActorLifecycle("owner_changed", pActor ? pActor->formID : kLifecycleUnknown, acMessage.ServerId, acMessage.OwnershipEpoch, acMessage.OwnerPlayerId);
    spdlog::info("Actor {:X} is now owned by player {:X} at epoch {}", acMessage.ServerId, acMessage.OwnerPlayerId, acMessage.OwnershipEpoch);
}

void CharacterService::OnRemoveCharacter(const NotifyRemoveCharacter& acMessage) const noexcept
{
    m_pendingOwnershipDeclines.erase(acMessage.ServerId);

    auto view = m_world.view<RemoteComponent>();

    const auto itor = std::find_if(std::begin(view), std::end(view), [id = acMessage.ServerId, view](entt::entity entity) { return view.get<RemoteComponent>(entity).Id == id; });

    if (itor != std::end(view))
    {
        const auto cEntity = *itor;
        if (auto* pFormIdComponent = m_world.try_get<FormIdComponent>(cEntity))
        {
            Actor* pActor = Cast<Actor>(TESForm::GetById(pFormIdComponent->Id));
            if (pActor && pActor->IsTemporary() && !FindLocalPilotAlias(pActor))
                CharacterService::DeleteTempActor(pFormIdComponent->Id);
            else if (pActor)
                pActor->GetExtension()->SetRemote(false);
        }

        if (!m_world.valid(cEntity))
            return;

        DeleteRemoteEntityComponents(cEntity);
        if (m_world.orphan(cEntity))
            m_world.destroy(cEntity);
    }
}

void CharacterService::OnNotifyRespawn(const NotifyRespawn& acMessage) const noexcept
{
    auto view = m_world.view<FormIdComponent, RemoteComponent>();
    const auto entityIt = std::find_if(view.begin(), view.end(), [view, id = acMessage.ActorId](auto aEntity) { return view.get<RemoteComponent>(aEntity).Id == id; });

    if (entityIt == view.end())
    {
        spdlog::error("Actor to respawn not found in: {:X}", acMessage.ActorId);
        return;
    }

    const auto cId = *entityIt;
    const uint32_t cFormId = view.get<FormIdComponent>(cId).Id;
    CancelServerAssignment(cId, cFormId);

    if (m_world.valid(cId))
    {
        m_world.remove<EarlyAnimationBufferComponent>(cId);

        if (m_world.all_of<FormIdComponent>(cId))
            m_world.remove<FormIdComponent>(cId);

        if (m_world.orphan(cId))
            m_world.destroy(cId);
    }

    RequestRespawn request;
    request.ActorId = acMessage.ActorId;

    m_transport.Send(request);
}

void CharacterService::OnBeastFormChange(const BeastFormChangeEvent& acEvent) const noexcept
{
    auto view = m_world.view<FormIdComponent>();

    const auto it = std::find_if(view.begin(), view.end(), [view](auto entity) { return view.get<FormIdComponent>(entity).Id == 0x14; });
    if (it == view.end())
    {
        spdlog::warn("{}: player entity not found.", __FUNCTION__);
        return;
    }

    std::optional<uint32_t> serverIdRes = Utils::GetServerId(*it);
    if (!serverIdRes.has_value())
    {
        spdlog::error("{}: failed to find server id", __FUNCTION__);
        return;
    }

    uint32_t serverId = serverIdRes.value();

    RequestRespawn request;
    request.ActorId = serverId;

    Actor* pActor = Utils::GetByServerId<Actor>(serverId);
    if (!pActor)
    {
        spdlog::warn(__FUNCTION__ ": could not find actor for server id {:X}", serverId);
        return;
    }

    TESNPC* pNpc = Cast<TESNPC>(pActor->baseForm);
    if (!pNpc)
    {
        spdlog::warn(__FUNCTION__ ": could not find actor baseform for server id {:X}", serverId);
        return;
    }

    pNpc->Serialize(&request.AppearanceBuffer);
    request.ChangeFlags = pNpc->GetChangeFlags();

    m_transport.Send(request);
}

void CharacterService::OnMountEvent(const MountEvent& acEvent) const noexcept
{
    auto view = m_world.view<FormIdComponent>();

    const auto riderIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.RiderID, view](auto entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (riderIt == std::end(view))
    {
        spdlog::warn("Rider not found, form id: {:X}", acEvent.RiderID);
        return;
    }

    const entt::entity cRiderEntity = *riderIt;
    const auto* pRiderLocalComponent = m_world.try_get<LocalComponent>(cRiderEntity);
    if (!pRiderLocalComponent)
        return;

    const auto mountIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.MountID, view](auto entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (mountIt == std::end(view))
    {
        spdlog::warn("Mount not found, form id: {:X}", acEvent.MountID);
        return;
    }

    const entt::entity cMountEntity = *mountIt;

    uint32_t mountServerId = 0;
    uint32_t mountOwnershipEpoch = 0;
    if (const auto* pMountLocalComponent = m_world.try_get<LocalComponent>(cMountEntity))
    {
        mountServerId = pMountLocalComponent->Id;
        mountOwnershipEpoch = pMountLocalComponent->OwnershipEpoch;
    }
    else if (const auto* pMountRemoteComponent = m_world.try_get<RemoteComponent>(cMountEntity))
    {
        mountServerId = pMountRemoteComponent->Id;
        mountOwnershipEpoch = pMountRemoteComponent->OwnershipEpoch;
    }
    else
        return;

    MountRequest request{};
    request.RiderId = pRiderLocalComponent->Id;
    request.RiderOwnershipEpoch = pRiderLocalComponent->OwnershipEpoch;
    request.MountId = mountServerId;
    request.MountOwnershipEpoch = mountOwnershipEpoch;

    m_transport.Send(request);
}

void CharacterService::OnNotifyMount(const NotifyMount& acMessage) const noexcept
{
    const auto cVerdict = m_world.GetActorBindings().ExecuteRemoteMount(
        acMessage.RiderId, acMessage.MountId,
        [](Actor* apRider, Actor* apMount)
        {
            apRider->InitiateMountPackage(apMount);
        });
    if (cVerdict == ActorBindings::Verdict::UnknownEntity)
    {
        spdlog::warn("Cannot apply mount update for rider {:X} onto mount {:X}: binding unavailable", acMessage.RiderId, acMessage.MountId);
    }
}

void CharacterService::OnInitPackageEvent(const InitPackageEvent& acEvent) const noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>();

    const auto actorIt = std::find_if(std::begin(view), std::end(view), [id = acEvent.ActorId, view](auto entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (actorIt == std::end(view))
        return;

    const entt::entity cActorEntity = *actorIt;

    std::optional<uint32_t> actorServerIdRes = Utils::GetServerId(cActorEntity);
    if (!actorServerIdRes.has_value())
    {
        spdlog::error("{}: failed to find server id", __FUNCTION__);
        return;
    }

    NewPackageRequest request;
    request.ActorId = actorServerIdRes.value();
    if (!m_world.GetModSystem().GetServerModId(acEvent.PackageId, request.PackageId.ModId, request.PackageId.BaseId))
        return;

    m_transport.Send(request);
}

void CharacterService::OnNotifyNewPackage(const NotifyNewPackage& acMessage) const noexcept
{
    auto remoteView = m_world.view<RemoteComponent, FormIdComponent>();
    const auto remoteIt = std::find_if(std::begin(remoteView), std::end(remoteView), [remoteView, Id = acMessage.ActorId](auto entity) { return remoteView.get<RemoteComponent>(entity).Id == Id; });

    if (remoteIt == std::end(remoteView))
    {
        spdlog::warn("Actor for package with remote id {:X} not found.", acMessage.ActorId);
        return;
    }

    auto formIdComponent = remoteView.get<FormIdComponent>(*remoteIt);

    const TESForm* pForm = TESForm::GetById(formIdComponent.Id);
    Actor* pActor = Cast<Actor>(pForm);

    const uint32_t cPackageFormId = World::Get().GetModSystem().GetGameId(acMessage.PackageId);
    const TESForm* pPackageForm = TESForm::GetById(cPackageFormId);
    if (!pPackageForm)
    {
        spdlog::warn("Actor package not found, base id: {:X}, mod id: {:X}", acMessage.PackageId.BaseId, acMessage.PackageId.ModId);
        return;
    }

    TESPackage* pPackage = Cast<TESPackage>(pPackageForm);

    pActor->SetPackage(pPackage);
}

void CharacterService::OnAddExperienceEvent(const AddExperienceEvent& acEvent) noexcept
{
    m_cachedExperience += acEvent.Experience;
}

void CharacterService::OnNotifySyncExperience(const NotifySyncExperience& acMessage) noexcept
{
    PlayerCharacter* pPlayer = PlayerCharacter::Get();

    if (PlayerCharacter::LastUsedCombatSkill == -1)
        return;

    pPlayer->AddSkillExperience(PlayerCharacter::LastUsedCombatSkill, acMessage.Experience);
}

// Whether the phase waits on a package of an NPC remote here. Packages only complete on the client running the NPC's AI,
// so this copy of the scene can't get past the phase on its own.
static bool IsPhaseStuckOnRemotePackage(BGSScene* apScene, uint32_t aPhaseIndex) noexcept
{
    // A phase with completion conditions ends once they pass, even mid-action, so this copy catches up within milliseconds.
    const BGSScenePhase* pPhase = apScene->phases[aPhaseIndex];
    if (!pPhase || pPhase->HasCompletionConditions())
        return false;

    for (BGSSceneAction* pAction : apScene->actions)
    {
        if (!pAction || pAction->GetType() != BGSSceneAction::Type::kPackage || !pAction->BlocksPhase(aPhaseIndex))
            continue;

        Actor* pActor = Cast<Actor>(apScene->owningQuest ? apScene->owningQuest->GetAliasedRef(pAction->actorId) : nullptr);
        ActorExtension* pExtension = pActor ? pActor->GetExtension() : nullptr;
        if (pExtension && pExtension->IsRemote())
            return true;
    }

    return false;
}

// Whether the local copy of the line's scene voices it itself or already did, so the sender's would cut it off and end the
// phase early. A copy stuck in an earlier phase on a remote NPC's package never reaches the line, so it plays the sender's.
static bool IsLineVoicedByLocalScene(Actor* apActor, const GameId& acSceneId, uint32_t aScenePhase) noexcept
{
    BGSScene* pScene = apActor->GetCurrentScene();
    if (!acSceneId || !pScene || !pScene->isPlaying || pScene->formID != World::Get().GetModSystem().GetGameId(acSceneId))
        return false;

    // At or past the sender's phase. A phase index past the end means the scene is starting or ending here.
    const uint32_t cPhase = pScene->currentPhaseIndex;
    if (cPhase >= aScenePhase || cPhase >= pScene->phases.length)
        return true;

    return !IsPhaseStuckOnRemotePackage(pScene, cPhase);
}

void CharacterService::OnDialogueEvent(const DialogueEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
    auto entityIt = std::find_if(view.begin(), view.end(), [view, formId = acEvent.ActorID](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (entityIt == view.end())
        return;

    auto serverIdRes = Utils::GetServerId(*entityIt);
    if (!serverIdRes)
    {
        spdlog::error("{}: server id not found for form id {:X}", __FUNCTION__, acEvent.ActorID);
        return;
    }

    DialogueRequest request{};
    request.ServerId = serverIdRes.value();
    request.SoundFilename = acEvent.VoiceFile;
    if (acEvent.SceneID && m_world.GetModSystem().GetServerModId(acEvent.SceneID, request.SceneId))
        request.ScenePhase = acEvent.ScenePhase;

    m_transport.Send(request);
}

void CharacterService::OnNotifyDialogue(const NotifyDialogue& acMessage) noexcept
{
    // A member can initiate dialogue with an NPC owned by this client.
    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ServerId);
    if (!pActor)
        return;

    // Every client plays scenes itself, the local copy usually voices the line. Menu and other-scene lines still play.
    if (IsLineVoicedByLocalScene(pActor, acMessage.SceneId, acMessage.ScenePhase))
    {
        spdlog::info(
            "Skipping remote dialogue for actor {:X}, sender's phase {}, it plays the same scene {:X} here, file: {}", pActor->formID, acMessage.ScenePhase,
            pActor->GetCurrentScene()->formID, acMessage.SoundFilename);
        return;
    }

    pActor->StopCurrentDialogue(true);
    pActor->SpeakSound(acMessage.SoundFilename.c_str());
}

void CharacterService::OnSubtitleEvent(const SubtitleEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
    auto entityIt = std::find_if(view.begin(), view.end(), [view, formId = acEvent.SpeakerID](auto entity) { return view.get<FormIdComponent>(entity).Id == formId; });

    if (entityIt == view.end())
        return;

    auto serverIdRes = Utils::GetServerId(*entityIt);
    if (!serverIdRes)
    {
        spdlog::error("{}: server id not found for form id {:X}", __FUNCTION__, acEvent.SpeakerID);
        return;
    }

    SubtitleRequest request{};
    request.ServerId = serverIdRes.value();
    request.Text = acEvent.Text;
    request.TopicFormId = acEvent.TopicFormID;
    if (acEvent.SceneID && m_world.GetModSystem().GetServerModId(acEvent.SceneID, request.SceneId))
        request.ScenePhase = acEvent.ScenePhase;

    m_transport.Send(request);
}

void CharacterService::OnNotifySubtitle(const NotifySubtitle& acMessage) noexcept
{
    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ServerId);
    if (!pActor)
        return;

    // The local copy of the scene shows its own subtitle, see OnNotifyDialogue. Only the actor's own voice line ending
    // hides a subtitle, so a remote one arriving after the local line has finished would stay on screen.
    if (IsLineVoicedByLocalScene(pActor, acMessage.SceneId, acMessage.ScenePhase))
        return;

    // This is only for fallout 4
    TESTopicInfo* pInfo = nullptr;
    pInfo = Cast<TESTopicInfo>(TESForm::GetById(acMessage.TopicFormId));

    SubtitleManager::Get()->ShowSubtitle(pActor, acMessage.Text.c_str(), pInfo);
}

void CharacterService::OnNotifyActorTeleport(const NotifyActorTeleport& acMessage) noexcept
{
    auto& modSystem = m_world.GetModSystem();

    const uint32_t cActorId = World::Get().GetModSystem().GetGameId(acMessage.FormId);
    Actor* pActor = Cast<Actor>(TESForm::GetById(cActorId));
    if (!pActor)
    {
        if (cActorId == 0)
            spdlog::debug(
                __FUNCTION__ ": actor form {:X}:{:X} not resolved on this client (missing mod or unmapped), skipping teleport",
                acMessage.FormId.ModId, acMessage.FormId.BaseId);
        else
            spdlog::debug(
                __FUNCTION__ ": actor {:X} (form {:X}:{:X}) not loaded locally for teleport to worldspace {:X}:{:X}, cell {:X}:{:X}",
                cActorId, acMessage.FormId.ModId, acMessage.FormId.BaseId,
                acMessage.WorldSpaceId.ModId, acMessage.WorldSpaceId.BaseId,
                acMessage.CellId.ModId, acMessage.CellId.BaseId);
        return;
    }

    auto formView = m_world.view<FormIdComponent>();
    const auto entityIt = std::find_if(std::begin(formView), std::end(formView), [cActorId, formView](entt::entity entity) { return formView.get<FormIdComponent>(entity).Id == cActorId; });
    const entt::entity cEntity = entityIt != std::end(formView) ? *entityIt : entt::null;
    if (cEntity != entt::null && m_world.all_of<LocalComponent>(cEntity))
    {
        spdlog::debug(__FUNCTION__ ": ignored teleport for locally owned actor {:X}", cActorId);
        return;
    }

    // MoveActor reports its own failure; route tracked remote actors through EngineBridge::ActorBindingTracker
    // so binding generation and reentrancy are validated around MoveTo.
    bool moved = false;
    if (cEntity != entt::null)
    {
        if (const auto* pRemote = m_world.try_get<RemoteComponent>(cEntity))
        {
            const uint32_t cServerId = pRemote->Id;
            const uint32_t cEpoch = pRemote->OwnershipEpoch;
            const auto cVerdict = m_world.GetActorBindings().ExecuteRemoteOperation(
                cServerId, cEpoch, ActorBindings::Operation::MoveTo, Lifecycle::Operation::MoveActor,
                [this, &acMessage, &moved](Actor* apActor)
                {
                    moved = MoveActor(apActor, acMessage.WorldSpaceId, acMessage.CellId, acMessage.Position);
                });
            if (cVerdict != ActorBindings::Verdict::Ok && !moved)
                return;
        }
        else
        {
            moved = MoveActor(pActor, acMessage.WorldSpaceId, acMessage.CellId, acMessage.Position);
        }
    }
    else
    {
        moved = MoveActor(pActor, acMessage.WorldSpaceId, acMessage.CellId, acMessage.Position);
    }

    if (!moved)
    {
        spdlog::warn(__FUNCTION__ ": teleport skipped for actor {:X} (destination cell unavailable or outside player's worldspace)", cActorId);
        return;
    }

    if (cEntity != entt::null && m_world.valid(cEntity) && m_world.any_of<RemoteComponent, InterpolationComponent>(cEntity))
        InterpolationSystem::Setup(m_world, cEntity).Position = acMessage.Position;

    spdlog::info("Successfully teleported actor, form id: {:X}, world space: {:X}, cell: {:X}, position: ({}, {}, {})", cActorId, acMessage.WorldSpaceId.BaseId, acMessage.CellId.BaseId, acMessage.Position.x, acMessage.Position.y, acMessage.Position.z);
}

void CharacterService::OnPartyJoinedEvent(const PartyJoinedEvent& acEvent) noexcept
{
    // Takes ownership of all actors
    if (acEvent.IsLeader)
    {
        auto view = m_world.view<FormIdComponent>(entt::exclude<ObjectComponent>);
        Vector<entt::entity> entities(view.begin(), view.end());

        for (auto entity : entities)
            ProcessNewEntity(entity);
    }
}

bool CharacterService::MoveActor(const Actor* apActor, const GameId& acWorldSpaceId, const GameId& acCellId, const Vector3_NetQuantize& acPosition) const noexcept
{
    if (!apActor)
        return false;

    TESObjectCELL* pCell = nullptr;
    if (!acWorldSpaceId)
    {
        const uint32_t cCellId = m_world.GetModSystem().GetGameId(acCellId);
        pCell = Cast<TESObjectCELL>(TESForm::GetById(cCellId));
    }
    // In case of lazy-loading of exterior cells
    else
    {
        const uint32_t cWorldSpaceId = m_world.GetModSystem().GetGameId(acWorldSpaceId);
        TESWorldSpace* const pWorldSpace = Cast<TESWorldSpace>(TESForm::GetById(cWorldSpaceId));
        const PlayerCharacter* const pPlayer = PlayerCharacter::Get();
        const bool cSameWorldSpace = pPlayer && pWorldSpace == pPlayer->GetWorldSpace();
        if (ActorNativeGuard::ShouldSkipMoveToOtherWorldSpace(
                apActor->formID == 0x14, pWorldSpace != nullptr, pPlayer != nullptr, cSameWorldSpace))
        {
            spdlog::info(
                __FUNCTION__ ": skipped moving actor {:X} to worldspace {:X}, the player isn't in it",
                apActor->formID, cWorldSpaceId);
            return false;
        }
        if (pWorldSpace)
        {
            GridCellCoords coordinates = GridCellCoords::CalculateGridCellCoords(acPosition);
            pCell = pWorldSpace->LoadCell(coordinates.X, coordinates.Y);
        }
    }

    if (!ActorNativeGuard::CanMoveActorToCell(apActor->formID == 0x14, pCell != nullptr, pCell && pCell->loadedCellData != nullptr))
    {
        spdlog::warn(__FUNCTION__ ": skipped move for actor {:X} because destination cell {:X} is null or unloaded (#69), worldspace: {:X}, cell: {:X}, position: {}, {}, {}", apActor->formID, pCell ? pCell->formID : 0u, acWorldSpaceId.BaseId, acCellId.BaseId, acPosition.x, acPosition.y, acPosition.z);
        return false;
    }

    const float cDx = acPosition.x - apActor->position.x;
    const float cDy = acPosition.y - apActor->position.y;
    const float cDz = acPosition.z - apActor->position.z;
    const float cDistSq = cDx * cDx + cDy * cDy + cDz * cDz;
    if (ActorNativeGuard::ShouldSkipRedundantSameCellMoveTo(
            apActor->parentCell == pCell, const_cast<Actor*>(apActor)->GetNiNode() != nullptr, apActor->actorState.GetSitSleepState(), cDistSq))
    {
        return true;
    }

    {
        Lifecycle::NativeScope scope(Lifecycle::Operation::MoveActor, Lifecycle::kUnknown, apActor->formID);
        apActor->MoveTo(pCell, acPosition);
    }
    return true;
}

void CharacterService::ProcessNewEntity(entt::entity aEntity) const noexcept
{
    if (!m_transport.IsOnline())
        return;

    auto& formIdComponent = m_world.get<FormIdComponent>(aEntity);

    Actor* const pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
    if (!pActor)
    {
        spdlog::warn(__FUNCTION__ ": actor for new entity not found, form id: {:X}", formIdComponent.Id);
        return;
    }

    if (auto* pRemoteComponent = m_world.try_get<RemoteComponent>(aEntity); pRemoteComponent)
    {
        // TODO(cosideci): don't just take all actors (i.e. from other parties),
        // maybe check it server side, add a variable to the request.
        if (m_world.GetPartyService().IsLeader() && !pActor->IsTemporary() && !pActor->IsMount())
        {
            spdlog::info("Sending ownership claim for actor {:X} with server id {:X}", pActor->formID, pRemoteComponent->Id);

            RequestOwnership(pActor->formID, pRemoteComponent->Id, aEntity);
        }
        else
        {
            spdlog::info("New entity remotely managed, form id: {:X}, server id: {:X}", pActor->formID, pRemoteComponent->Id);
            const uint32_t cGen = m_world.GetActorBindings().GetGeneration(pRemoteComponent->Id);
            Lifecycle::Recorder::Get().Record(
                Lifecycle::Event::RemoteBound, Lifecycle::Phase::Point, pRemoteComponent->Id, pActor->formID,
                pRemoteComponent->OwnershipEpoch, 0, 0, cGen);
        }

        return;
    }

    if (m_world.any_of<RemoteComponent, LocalComponent, WaitingForAssignmentComponent>(aEntity))
        return;

    CacheSystem::Setup(World::Get(), aEntity, pActor);

    RequestServerAssignment(aEntity);
}

void CharacterService::RequestServerAssignment(const entt::entity aEntity) const noexcept
{
    if (!m_transport.IsOnline())
        return;

    static uint32_t sCookieSeed = 0;

    const auto& formIdComponent = m_world.get<FormIdComponent>(aEntity);

    auto* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
    if (!pActor)
        return;

    TESNPC* pNpc = Cast<TESNPC>(pActor->baseForm);
    if (!pNpc)
        return;

    AssignCharacterRequest message{};

    message.Cookie = sCookieSeed;

    if (!m_world.GetModSystem().GetServerModId(formIdComponent.Id, message.ReferenceId))
    {
        spdlog::error("Server reference id not found for form id {:X}", formIdComponent.Id);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pActor->parentCell->formID, message.CellId))
    {
        spdlog::error("Server cell id not found for cell id {:X}", pActor->parentCell->formID);
        return;
    }

    if (const auto pWorldSpace = pActor->GetWorldSpace())
    {
        if (!m_world.GetModSystem().GetServerModId(pWorldSpace->formID, message.WorldSpaceId))
            return;
    }

    message.Position = pActor->position;
    message.Rotation.x = pActor->rotation.x;
    message.Rotation.y = pActor->rotation.z;

    // Serialize the base form
    const auto isPlayer = (formIdComponent.Id == 0x14);
    const auto isTemporary = pActor->formID >= 0xFF000000;

    // QER pilot: tell the server which verified quest alias created this local actor, so that every client's copy of
    // the same alias maps to one canonical entity. TESQuest::GetAliasedRef is the engine's own alias resolution (already
    // used for scenes); the alias table is limited to the verified MQ104 actor aliases. Nothing is bound or deleted here.
    if (isTemporary && !isPlayer)
    {
        const auto* pAlias = FindLocalPilotAlias(pActor);
        if (pAlias && m_world.GetModSystem().GetServerModId(pAlias->QuestFormId, message.QuestId))
        {
            message.QuestAliasId = pAlias->AliasId;
            spdlog::info("[QER] local actor {:X} is quest alias {} ({}) of quest {:X}", pActor->formID, pAlias->Name, pAlias->AliasId, pAlias->QuestFormId);
        }
    }

    if (isPlayer)
    {
        pNpc->MarkChanged(0x2000800);
    }

    const auto changeFlags = pNpc->GetChangeFlags();

    if (isPlayer || changeFlags != 0)
    {
        message.ChangeFlags = changeFlags;
        pNpc->Serialize(&message.AppearanceBuffer);
    }

    if (isPlayer)
    {
        auto& entries = message.FaceTints.Entries;

        const auto& tints = PlayerCharacter::Get()->GetTints();

        entries.resize(tints.length);

        for (auto i = 0u; i < tints.length; ++i)
        {
            entries[i].Alpha = tints[i]->alpha;
            entries[i].Color = tints[i]->color;
            entries[i].Type = tints[i]->type;

            if (tints[i]->texture)
                entries[i].Name = tints[i]->texture->name.AsAscii();
        }
    }

    if (isPlayer)
    {
        auto& questLog = message.QuestContent.Entries;
        auto& modSystem = m_world.GetModSystem();

        for (const auto& objective : PlayerCharacter::Get()->objectives)
        {
            auto* pQuest = objective.instance->quest;
            if (!pQuest)
                continue;

            if (!QuestService::IsNonSyncableQuest(pQuest))
            {
                GameId id{};

                if (modSystem.GetServerModId(pQuest->formID, id))
                {
                    auto& entry = questLog.emplace_back();
                    entry.Stage = pQuest->currentStage;
                    entry.Id = id;
                }
            }
        }

        // remove duplicates
        const auto ip = std::unique(questLog.begin(), questLog.end());
        questLog.resize(std::distance(questLog.begin(), ip));
    }

    message.CurrentActorData = BuildActorData(pActor);

    message.FactionsContent = pActor->GetFactions();
    message.IsDragon = ActorNativeGuard::UseExtendedDragonGrid(pActor->IsDragon(), pActor->actorState.GetFlyState());
    message.IsMount = pActor->IsMount();
    message.IsPlayerSummon = pActor->GetCommandingActor() && pActor->GetCommandingActor()->formID == 0x14;

    if (const TESNPC* pPick = pActor->GetLeveledPick())
    {
        const uint32_t pickFormId = pPick->formID;
        if (m_world.GetModSystem().GetServerModId(pickFormId, message.LeveledNpcPickId))
            spdlog::info("Captured leveled NPC pick {:X} for actor {:X} (base {:X})", pickFormId, pActor->formID, pNpc->formID);
        else
            spdlog::warn("Leveled NPC pick {:X} has no server id, identity sync skipped", pickFormId);
    }
    else if (pNpc->IsTemporary())
    {
        spdlog::info("No leveled pick recoverable for temp base {:X} (actor {:X}), identity sync unavailable", pNpc->formID, pActor->formID);
    }

    if (pNpc->IsTemporary())
        pNpc = pNpc->GetTemplateBase();

    if (isTemporary)
    {
        if (pNpc && !m_world.GetModSystem().GetServerModId(pNpc->formID, message.FormId))
        {
            spdlog::error("Server NPC form id not found for form id {:X}", pNpc->formID);
            return;
        }
    }

    // Serialize actions
    ActorLatestAction::TryGet(pActor->formID, message.LatestAction);
    pActor->SaveAnimationVariables(message.LatestAction.Variables);

    spdlog::info("Request id: {:X}, cookie: {:X}, entity: {:X}", formIdComponent.Id, sCookieSeed, to_integral(aEntity));

    if (m_transport.Send(message))
    {
        m_world.emplace<WaitingForAssignmentComponent>(aEntity, sCookieSeed);

        sCookieSeed++;
    }
}

void CharacterService::CancelServerAssignment(const entt::entity aEntity, const uint32_t aFormId) const noexcept
{
    if (m_world.all_of<RemoteComponent>(aEntity))
    {
        Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId));

        if (pActor)
        {
            if (pActor->IsTemporary() && !FindLocalPilotAlias(pActor))
            {
                spdlog::info("Temporary Remote Deleted {:X}", aFormId);
                pActor->Delete();
            }
            else
            {
                pActor->GetExtension()->SetRemote(false);
            }
        }

        DeleteRemoteEntityComponents(aEntity);

        return;
    }

    // Keep the cookie until the server response arrives so awarded ownership can be relinquished.
    if (m_world.all_of<WaitingForAssignmentComponent>(aEntity))
    {
        auto& waitingComponent = m_world.get<WaitingForAssignmentComponent>(aEntity);
        waitingComponent.Cancelled = true;
        return;
    }

    if (m_world.all_of<LocalComponent>(aEntity))
    {
        auto& localComponent = m_world.get<LocalComponent>(aEntity);

        RequestOwnershipTransfer request{};
        request.ServerId = localComponent.Id;
        request.OwnershipEpoch = localComponent.OwnershipEpoch;
        request.Reason = OwnershipReleaseReason::Relinquish;

        if (Actor* pActor = Cast<Actor>(TESForm::GetById(aFormId)))
        {
            if (!pActor->IsTemporary())
            {
                auto& modSystem = m_world.GetModSystem();

                if (TESWorldSpace* pWorldSpace = pActor->GetWorldSpace())
                {
                    if (!modSystem.GetServerModId(pWorldSpace->formID, request.WorldSpaceId))
                        spdlog::error("World space id not found, despite having a world space, {:X}", pWorldSpace->formID);
                }

                if (TESObjectCELL* pCell = pActor->GetParentCellEx())
                {
                    if (!modSystem.GetServerModId(pCell->formID, request.CellId))
                        spdlog::error("Cell id not found, despite having a cell, {:X}", pCell->formID);
                }

                request.Position = pActor->position;
            }
        }

        spdlog::info(
            "Transferring ownership of local actor, server id: {:X}, epoch: {}, worldspace: {:X}, cell: {:X}, position: "
            "({}, {}, {})",
            request.ServerId, request.OwnershipEpoch, request.WorldSpaceId.BaseId, request.CellId.BaseId, request.Position.x, request.Position.y, request.Position.z);

        Lifecycle::Recorder::Get().Record(Lifecycle::Event::OwnershipRelinquished, Lifecycle::Phase::Point, request.ServerId, kLifecycleUnknown, request.OwnershipEpoch, 0);
        m_transport.Send(request);

        m_world.remove<LocalAnimationComponent, LocalComponent>(aEntity);
    }
}

Actor* CharacterService::CreateCharacterForEntity(entt::entity aEntity) const noexcept
{
    auto* pWaitingFor3D = m_world.try_get<WaitingFor3D>(aEntity);
    auto* pInterpolationComponent = m_world.try_get<InterpolationComponent>(aEntity);

    if (!pWaitingFor3D || !pInterpolationComponent)
    {
        spdlog::error(__FUNCTION__ ": could not find WaitingFor3D or InterpolationComponent");
        return nullptr;
    }

    const auto* pRemote = m_world.try_get<RemoteComponent>(aEntity);
    const PlayerCharacter* pSpawnPlayer = PlayerCharacter::Get();
    if (!pRemote || !pSpawnPlayer || !pSpawnPlayer->parentCell || !pSpawnPlayer->parentCell->loadedCellData)
        return nullptr;

    const CharacterSpawnRequest acMessage = pWaitingFor3D->SpawnRequest;
    const glm::vec3 cTargetPos = pInterpolationComponent->Position;
    const uint32_t cRemoteServerId = pRemote->Id;
    const uint32_t cEpoch = pRemote->OwnershipEpoch;
    auto& bindings = m_world.GetActorBindings();
    const uint32_t cSession = bindings.GetSession();
    const uint64_t cSnapshotVersion = pWaitingFor3D->SnapshotVersion;
    const auto cIsBindingCurrent = [&]() noexcept {
        if (!m_world.valid(aEntity) || bindings.GetSession() != cSession)
            return false;
        const auto* pCurrentRemote = m_world.try_get<RemoteComponent>(aEntity);
        return pCurrentRemote && pCurrentRemote->Id == cRemoteServerId && pCurrentRemote->OwnershipEpoch == cEpoch &&
               m_world.all_of<WaitingFor3D>(aEntity);
    };
    const auto cIsSnapshotCurrent = [&]() noexcept {
        if (!cIsBindingCurrent())
            return false;
        const auto* pCurrentWaiting = m_world.try_get<WaitingFor3D>(aEntity);
        return pCurrentWaiting && pCurrentWaiting->SnapshotVersion == cSnapshotVersion;
    };

    Actor* pActor = nullptr;

    // Custom forms
    if (acMessage.FormId == GameId{})
    {
        TESNPC* pNpc = nullptr;

        if (acMessage.BaseId != GameId{})
        {
            // Prefer the owner's resolved leveled pick over the lossy template base
            if (acMessage.LeveledNpcPickId != GameId{})
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.LeveledNpcPickId)));

            if (!pNpc)
                pNpc = Cast<TESNPC>(TESForm::GetById(m_world.GetModSystem().GetGameId(acMessage.BaseId)));

            if (!pNpc)
            {
                spdlog::error("Failed to retrieve NPC, it will not be spawned, possibly missing mod");
                return nullptr;
            }

            pNpc->Deserialize(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
        }
        else
        {
            pNpc = TESNPC::Create(acMessage.AppearanceBuffer, acMessage.ChangeFlags);
            if (!cIsBindingCurrent())
                return nullptr;
            FaceGenSystem::Setup(m_world, aEntity, acMessage.FaceTints);
        }

        if (pNpc && cIsBindingCurrent())
            pActor = Actor::Create(pNpc);
    }

    if (!pActor)
    {
        spdlog::error(__FUNCTION__ ": could not spawn actor for remote server id {:X}.", cRemoteServerId);
        return nullptr;
    }

    const uint32_t cSpawnedFormId = pActor->formID;
    GamePtr<Actor> actorRef(pActor);
    const auto cResolveCurrentActor = [&]() noexcept -> Actor* {
        Actor* pCurrent = Cast<Actor>(TESForm::GetById(cSpawnedFormId));
        return pCurrent == *actorRef ? pCurrent : nullptr;
    };
    // EVB-REV-BUG05-01 F1: give up this attempt without touching another actor. Delete the temporary actor only while
    // its form id still resolves to it, and release the cached id so a reused id is never moved or bound here.
    const auto cAbandonSpawn = [&]() noexcept -> Actor* {
        if (cResolveCurrentActor())
            CharacterService::DeleteTempActor(cSpawnedFormId);
        if (m_world.valid(aEntity))
        {
            if (auto* pRemote = m_world.try_get<RemoteComponent>(aEntity);
                pRemote && ActorNativeGuard::ShouldReleaseLostSpawnCache(pRemote->CachedRefId, cSpawnedFormId))
                pRemote->CachedRefId = 0;
        }
        return nullptr;
    };

    // Immediately bind CachedRefId if the entity/binding is still current, or delete the newly created
    // temporary actor right away so reentrancy can never leak an orphan or spawn duplicates (EVB-NAT-07).
    if (!cIsBindingCurrent())
        return cAbandonSpawn();
    m_world.get<RemoteComponent>(aEntity).CachedRefId = cSpawnedFormId;

    // If a benign same-epoch update bumped SnapshotVersion during Actor::Create, stop applying the stale
    // copy here but keep CachedRefId bound so RunRemoteUpdates applies the fresh WaitingFor3D snapshot.
    if (!cIsSnapshotCurrent())
    {
        if (Actor* pCurrent = cResolveCurrentActor())
            return pCurrent;
        return cAbandonSpawn();
    }

    pActor->GetExtension()->SetRemote(true);
    pActor->rotation.x = acMessage.Rotation.x;
    pActor->rotation.z = acMessage.Rotation.y;
    if (PlayerCharacter* pPlayer = PlayerCharacter::Get();
        pPlayer && pPlayer->parentCell && pPlayer->parentCell->loadedCellData)
    {
        const float cDx = cTargetPos.x - pActor->position.x;
        const float cDy = cTargetPos.y - pActor->position.y;
        const float cDz = cTargetPos.z - pActor->position.z;
        const float cDistSq = cDx * cDx + cDy * cDy + cDz * cDz;
        if (!ActorNativeGuard::ShouldSkipRedundantSameCellMoveTo(
                pActor->parentCell == pPlayer->parentCell, pActor->GetNiNode() != nullptr,
                pActor->actorState.GetSitSleepState(), cDistSq))
        {
            pActor->MoveTo(pPlayer->parentCell, cTargetPos);
            if (!cIsBindingCurrent())
                return cAbandonSpawn();
            pActor = cResolveCurrentActor();
            if (!pActor)
                return cAbandonSpawn();
            if (!cIsSnapshotCurrent())
                return pActor;
        }
    }
    if (acMessage.FormId == GameId{} && ConsumeLostSpawnFault())
        return cAbandonSpawn();
    // Clamp lethal health until WaitingFor3D observes loaded 3D, protect remote essential/player actors (#645), and never
    // apply the server's lethal mirror to a living remote copy (AUD-CMB-01, EVB-REV-CMB-01 F2).
    const bool cClampSpawnHealth = acMessage.IsDead || pActor->GetNiNode() == nullptr || acMessage.IsPlayer || pActor->IsEssentialEx() ||
        ActorNativeGuard::ShouldClampNonOwnerLethalHealth(acMessage.IsDead, pActor->IsDead());
    pActor->SetActorValues(SanitizeActorValuesBeforeKill(acMessage.InitialActorValues, cClampSpawnHealth));
    if (!cIsBindingCurrent())
        return cAbandonSpawn();
    pActor = cResolveCurrentActor();
    if (!pActor)
        return cAbandonSpawn();
    if (!cIsSnapshotCurrent())
        return pActor;

    pActor->GetExtension()->SetPlayer(acMessage.IsPlayer);
    if (acMessage.IsPlayer)
    {
        pActor->SetIgnoreFriendlyHit(true);
        pActor->SetPlayerRespawnMode();
        if (cIsBindingCurrent())
            m_world.emplace_or_replace<PlayerComponent>(aEntity, acMessage.PlayerId);
    }

    if (acMessage.IsPlayerSummon)
    {
        if (PlayerCharacter* pPlayer = PlayerCharacter::Get())
            pActor->SetCommandingActor(pPlayer->GetHandle());
    }

    // Defer Kill()/Respawn() to WaitingFor3D: 1.7.104.0 Actor::KillImpl skips Havok ragdoll if Get3D() == nullptr,
    // which would leave dead remote actors standing upright with "[E] Search".
    if (!acMessage.IsDead && pActor->IsDead() && !ActorNativeGuard::ShouldDeferKillUntil3D(pActor->GetNiNode() != nullptr))
    {
        pActor->Respawn();
        if (!cIsBindingCurrent())
            return cAbandonSpawn();
    }

    Actor* pSpawned = cResolveCurrentActor();
    if (!pSpawned)
        return cAbandonSpawn();

    spdlog::info("Spawned character for entity, server id: {:X}", cRemoteServerId);
    return pSpawned;
}

ActorData CharacterService::BuildActorData(Actor* apActor) const noexcept
{
    ActorData actorData{};
    actorData.InitialActorValues = apActor->GetEssentialActorValues();
    actorData.InitialInventory = apActor->GetActorInventory();
    actorData.IsDead = apActor->IsDead();
    actorData.IsWeaponDrawn = apActor->actorState.IsWeaponFullyDrawn();

    return actorData;
}

void CharacterService::ApplyLeveledNpcPick(Actor* apActor, const GameId& acPickId) const noexcept
{
    if (acPickId == GameId{})
        return;

    TESNPC* pBase = Cast<TESNPC>(apActor->baseForm);
    if (!pBase)
        return;

    if (!LeveledNpcSystem::GetOriginalBase(apActor))
        {
        spdlog::warn("Leveled pick {:x}:{:x} received for actor {:X} without an original leveled base, keeping local base", acPickId.ModId, acPickId.BaseId, apActor->formID);
            return;
        }

    const uint32_t cPickId = World::Get().GetModSystem().GetGameId(acPickId);
    if (cPickId == 0)
    {
        spdlog::warn("Leveled NPC pick {:X}:{:X} not resolvable, possibly missing mod, keeping local pick", acPickId.ModId, acPickId.BaseId);
        return;
    }

    TESNPC* pPick = Cast<TESNPC>(TESForm::GetById(cPickId));
    if (!pPick)
    {
        spdlog::warn("Leveled NPC pick {:X} is not an NPC, keeping local pick", cPickId);
        return;
    }

    const TESNPC* pLocalPick = apActor->GetLeveledPick();
    const uint32_t localPickId = pLocalPick ? pLocalPick->formID : 0;

    // Even a pick matching the current base must supersede pending work.
    if (pBase->IsTemporary() && localPickId == cPickId && m_pendingLeveledConforms.find(apActor->formID) == m_pendingLeveledConforms.end())
    {
        spdlog::info("Leveled actor {:X} already matches owner's pick {:X}", apActor->formID, cPickId);
        return;
    }

    spdlog::info("Queued leveled NPC reconciliation for actor {:X}, base: {:X}, local pick: {:X}, owner's pick: {:X}",
        apActor->formID, pBase->formID, localPickId, cPickId);

    // Defer reference changes to the service update: cell attach may still own the actor here.
    // Queueing to the runner from a drained task would re-lock its drain mutex.
    // Preserve the stage when a newer pick arrives during a disable or rebuild.
    m_pendingLeveledConforms[apActor->formID] = cPickId;
}

void CharacterService::ProcessLeveledConforms() noexcept
{
    using ReconciliationStage = ActorExtension::ReconciliationStage;

    if (m_pendingLeveledConforms.empty())
        return;

    // Never touch references while the loading screen is up - the cell attach
    // owns them and mutating mid-stream crashes the loader
    UI* pUI = UI::Get();
    if (pUI && pUI->GetMenuOpen(BSFixedString("Loading Menu")))
        return;

    for (auto it = m_pendingLeveledConforms.begin(); it != m_pendingLeveledConforms.end();)
    {
        const uint32_t cPickFormId = it->second;

        Actor* pActor = Cast<Actor>(TESForm::GetById(it->first));
        TESNPC* pPick = Cast<TESNPC>(TESForm::GetById(cPickFormId));
        if (!pActor || pActor->IsDeleted() || !pPick)
        {
            if (pActor)
                pActor->GetExtension()->Reconciliation = ReconciliationStage::None;

            it = m_pendingLeveledConforms.erase(it);
            continue;
        }

        auto& stage = pActor->GetExtension()->Reconciliation;
        if (stage == ReconciliationStage::WaitingFor3D)
        {
            const auto* pCell = pActor->GetParentCellEx();
            if (!pCell || !pCell->IsAttached())
            {
                spdlog::info("Abandoning leveled NPC reconciliation for actor {:X} because its cell is not attached, pick: {:X}, cell state: {}, disabled: {}",
                    it->first, cPickFormId, pCell ? static_cast<int>(pCell->cellState) : -1, pActor->IsDisabled());
                stage = ReconciliationStage::None;
                it = m_pendingLeveledConforms.erase(it);
                continue;
            }

            if (pActor->IsDisabled() || !pActor->GetNiNode())
            {
                ++it;
                continue;
            }

            if (pActor->baseForm && pActor->baseForm->IsTemporary() && pActor->GetLeveledPick() == pPick)
            {
                spdlog::info("Completed leveled NPC reconciliation for actor {:X}, base: {:X}, pick: {:X}", it->first, pActor->baseForm->formID, cPickFormId);
                stage = ReconciliationStage::None;
                it = m_pendingLeveledConforms.erase(it);
                continue;
            }

            // A newer pick arrived during the rebuild; start its disable now.
            stage = ReconciliationStage::None;
        }

        if (stage == ReconciliationStage::WaitingForDisable)
        {
            if (!pActor->IsDisabled() || pActor->GetNiNode())
            {
                spdlog::debug("Waiting for leveled actor {:X} to finish disabling before applying pick {:X}, disabled: {}, has 3D: {}",
                    it->first, cPickFormId, pActor->IsDisabled(), pActor->GetNiNode() != nullptr);
                ++it;
                continue;
            }

            if (!LeveledNpcSystem::ApplyPick(pActor, pPick))
            {
                spdlog::warn("Could not rebuild leveled actor {:X} from its original base and pick {:X}, keeping local base", it->first, cPickFormId);
            pActor->EnableImpl();
                stage = ReconciliationStage::None;
                it = m_pendingLeveledConforms.erase(it);
                continue;
            }

            // Recompute the graph descriptor after changing picks; stale variable indices can cause out-of-bounds writes.
            pActor->GetExtension()->GraphDescriptorHash = 0;

            // Enable can return before the rebuilt 3D is available to discovery.
            stage = ReconciliationStage::WaitingFor3D;
            pActor->EnableImpl();
            spdlog::info("Re-enabled conformed leveled actor {:X}, base: {:X}, pick: {:X}, waiting for 3D",
                it->first, pActor->baseForm->formID, cPickFormId);
            ++it;
            continue;
        }

        if (!pActor->loadedState && !LeveledNpcSystem::IsLeveledNpcBase(Cast<TESNPC>(pActor->baseForm)))
        {
            // Wait for distant actors to load 3D; newer picks replace pending work and disconnects clear it.
            // Unresolved shells bypass this wait because they need a pick before they can load a model.
            ++it;
            continue;
        }

        // DisableImpl() is asynchronous: it only queues a request to disable this actor.
        // Wait for the disabled flag and old 3D removal before changing the base.
        pActor->DisableImpl();
        stage = ReconciliationStage::WaitingForDisable;
        ++it;
    }
}

void CharacterService::RunLocalUpdates() const noexcept
{
    // Remote clients show actors about one snapshot interval late, so players, mounts and actors in combat get every snapshot
    // and the rest every few. Assumes 60+ fps: 30ms keeps 60 fps gaps at two frames, with 33ms most were three (~25 Hz).
    constexpr auto cDelayBetweenSnapshots = 30ms;
    constexpr uint32_t cLowPrioritySnapshotDivider = 3;
    // Movement is unreliable, keeping each message around a single packet (~120 bytes per humanoid) means a lost packet
    // only drops a few actors
    constexpr size_t cMaxActorsPerMovementMessage = 8;

    static std::chrono::steady_clock::time_point lastSnapshotTimePoint;
    static uint32_t snapshotCount = 0;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSnapshotTimePoint < cDelayBetweenSnapshots)
        return;

    lastSnapshotTimePoint = now;
    const bool cIsFullSnapshot = ++snapshotCount % cLowPrioritySnapshotDivider == 0;

    RequestActionEvents actionsMessage;

    ClientReferencesMoveRequest movementMessage;
    movementMessage.Tick = m_transport.GetClock().GetCurrentTick();
    const bool cSendEpoch = (m_transport.GetCapabilities() & kCapMovementOwnershipEpoch) != 0;

    const auto* pPlayer = PlayerCharacter::Get();
    auto animatedLocalView = m_world.view<LocalComponent, LocalAnimationComponent, FormIdComponent>();

    for (auto entity : animatedLocalView)
    {
        auto& localComponent = animatedLocalView.get<LocalComponent>(entity);
        auto& animationComponent = animatedLocalView.get<LocalAnimationComponent>(entity);
        auto& formIdComponent = animatedLocalView.get<FormIdComponent>(entity);

        auto* pActor = Cast<Actor>(TESForm::GetById(formIdComponent.Id));
        if (!pActor)
            continue;

        // Remote clients play actions on the same timeline as movement, by the time playback reaches an action it waits
        // for the snapshot after it anyway, so sending actions along with that snapshot doesn't delay them
        AnimationSystem::SerializeActions(actionsMessage, localComponent, animationComponent);

        if (!cIsFullSnapshot && pActor != pPlayer && !pActor->IsMount() && !pActor->IsInCombat())
            continue;

        if (movementMessage.Updates.size() == cMaxActorsPerMovementMessage)
        {
            m_transport.Send(movementMessage, TiltedPhoques::kUnreliable);
            movementMessage.Updates.clear();
            movementMessage.OwnershipEpochs.clear();
        }

        AnimationSystem::SerializeMovement(m_world, pActor, movementMessage.Updates[localComponent.Id]);
        if (cSendEpoch)
            movementMessage.OwnershipEpochs[localComponent.Id] = localComponent.OwnershipEpoch;
    }

    if (!actionsMessage.Actions.empty())
        m_transport.Send(actionsMessage);

    // NoNagle on the last message sends everything queued this frame right away, in as few packets as possible
    if (!movementMessage.Updates.empty())
        m_transport.Send(movementMessage, TiltedPhoques::kUnreliableNoNagle);
}

void CharacterService::RunRemoteUpdates(const UpdateEvent& acUpdateEvent) noexcept
{
    // Each remote actor is played back on its owner's timeline, only as far behind as its snapshots need, see PlaybackClock.
    // Playback can only rely on snapshots that have been handled, so it runs on the time they were last picked up at.
    const double cNow = m_transport.GetLastPollTime();

    // Interpolation has to keep running even if the actor is not in view, otherwise we will never know if we need to spawn it.
    // Snapshot entity IDs before iterating because InterpolationSystem::Update can invoke reentrant MoveTo/ExitFurniture.
    auto interpolatedView = m_world.view<RemoteComponent, InterpolationComponent>();
    Vector<entt::entity> interpolatedCandidates(interpolatedView.begin(), interpolatedView.end());

    for (auto entity : interpolatedCandidates)
    {
        if (!m_world.valid(entity))
            continue;
        auto* pInterpolationComponent = m_world.try_get<InterpolationComponent>(entity);
        if (!pInterpolationComponent || !m_world.all_of<RemoteComponent>(entity))
            continue;

        auto* pFormIdComponent = m_world.try_get<FormIdComponent>(entity);

        Actor* pActor = nullptr;
        if (pFormIdComponent)
        {
            auto* pForm = TESForm::GetById(pFormIdComponent->Id);
            pActor = Cast<Actor>(pForm);
        }

        InterpolationSystem::Update(m_world, entity, pActor, *pInterpolationComponent, cNow);
    }

    auto animatedView = m_world.view<RemoteComponent, RemoteAnimationComponent, InterpolationComponent, FormIdComponent>();
    Vector<entt::entity> animatedCandidates(animatedView.begin(), animatedView.end());

    for (auto entity : animatedCandidates)
    {
        if (!m_world.valid(entity))
            continue;
        auto* pAnimationComponent = m_world.try_get<RemoteAnimationComponent>(entity);
        auto* pInterpolationComponent = m_world.try_get<InterpolationComponent>(entity);
        auto* pFormIdComponent = m_world.try_get<FormIdComponent>(entity);
        if (!pAnimationComponent || !pInterpolationComponent || !pFormIdComponent || !m_world.all_of<RemoteComponent>(entity))
            continue;

        auto* pForm = TESForm::GetById(pFormIdComponent->Id);
        auto* pActor = Cast<Actor>(pForm);
        if (!pActor)
            continue;

        // Actions run on the clock the interpolation pass above just advanced, so the body and its animations stay in step
        const auto cTick = InterpolationSystem::GetPlaybackTick(*pInterpolationComponent);

        AnimationSystem::Update(m_world, pActor, *pAnimationComponent, cTick);
    }

    auto facegenView = m_world.view<FormIdComponent, FaceGenComponent>();

    for (auto entity : facegenView)
    {
        auto& formIdComponent = facegenView.get<FormIdComponent>(entity);
        auto& faceGenComponent = facegenView.get<FaceGenComponent>(entity);

        const auto* pForm = TESForm::GetById(formIdComponent.Id);
        auto* pActor = Cast<Actor>(pForm);
        if (!pActor)
            continue;

        FaceGenSystem::Update(m_world, pActor, faceGenComponent);
    }

    auto waitingView = m_world.view<FormIdComponent, RemoteComponent, WaitingFor3D>();
    const Vector<entt::entity> waitingCandidates(waitingView.begin(), waitingView.end());

    auto& bindings = m_world.GetActorBindings();
    for (const auto entity : waitingCandidates)
    {
        if (!m_world.valid(entity))
            continue;

        const auto* pForm = m_world.try_get<FormIdComponent>(entity);
        const auto* pRemote = m_world.try_get<RemoteComponent>(entity);
        auto* pWaiting = m_world.try_get<WaitingFor3D>(entity);
        if (!pForm || !pRemote || !pWaiting)
            continue;

        const uint32_t cFormId = pForm->Id;
        const uint32_t cServerId = pRemote->Id;
        const uint32_t cEpoch = pRemote->OwnershipEpoch;
        const uint32_t cBindingGen = bindings.GetGeneration(cServerId);
        const uint32_t cSession = bindings.GetSession();
        const uint64_t cSnapshotVersion = pWaiting->SnapshotVersion;

        const auto cIsCurrentBinding = [&]() noexcept {
            if (!m_world.valid(entity) || bindings.GetSession() != cSession || !bindings.IsBindingCurrent(cServerId, cEpoch, cBindingGen))
                return false;
            const auto* pCurrentForm = m_world.try_get<FormIdComponent>(entity);
            const auto* pCurrentRemote = m_world.try_get<RemoteComponent>(entity);
            return pCurrentForm && pCurrentForm->Id == cFormId &&
                   pCurrentRemote && pCurrentRemote->Id == cServerId && pCurrentRemote->OwnershipEpoch == cEpoch;
        };
        const auto cResolvePendingActor = [&]() noexcept -> Actor* {
            if (!cIsCurrentBinding())
                return nullptr;
            const auto* pCurrentWaiting = m_world.try_get<WaitingFor3D>(entity);
            if (!pCurrentWaiting || pCurrentWaiting->SnapshotVersion != cSnapshotVersion)
                return nullptr;
            return Cast<Actor>(TESForm::GetById(cFormId));
        };

        Actor* pActor = cResolvePendingActor();
        if (!pActor || !pActor->GetNiNode())
        {
            pWaiting->CorpseReadyWaitMs = 0.0;
            continue;
        }

        // Swap to the owner's leveled pick before applying inventory/equipment/death (2c281fea):
        // ProcessLeveledConforms disables and re-enables the actor, which resets 3D and resurrects a corpse.
        const bool cPendingLeveledConform = m_pendingLeveledConforms.find(cFormId) != m_pendingLeveledConforms.end();
        if (ActorNativeGuard::ShouldDeferWaitingFor3DForLeveledConform(cPendingLeveledConform))
        {
            pWaiting->CorpseReadyWaitMs = 0.0;
            continue;
        }

        // Copy only the pending data used by this pass. Native calls can replace or mutate the ECS component.
        const CharacterSpawnRequest cSpawnRequest = pWaiting->SpawnRequest;
        const bool cHasFactions = pWaiting->HasFactions;
        const auto cDeathOrder = ActorNativeGuard::GetDeathReconcileOrder(pActor->IsDead(), cSpawnRequest.IsDead, false);
        if (cDeathOrder == ActorNativeGuard::DeathReconcileOrder::KillAfter && !pActor->IsDead())
        {
            // Verified 1.7.104.0 KillImpl (37896): physical furniture exit + ragdoll only run in a high process
            // (AIProcess::movementType == 0) with loaded 3D and a ready animation graph (ffdeead1).
            // EVB-REV-BATCH-A-01 F1: bound the loaded-3D wait so WaitingFor3D cannot stall forever.
            const bool cHasProcess = pActor->currentProcess != nullptr;
            const int8_t cProcessLevel = cHasProcess ? pActor->currentProcess->movementType : -1;
            const bool cHasMiddleProcess = cHasProcess && pActor->currentProcess->middleProcess != nullptr;
            const bool cHasReadyGraph = pActor->animationGraphHolder.IsReady();
            const auto cKillReadiness = ActorNativeGuard::DecideRemoteCorpseKillReadiness(
                true, cHasProcess, cProcessLevel, cHasMiddleProcess, cHasReadyGraph, cPendingLeveledConform,
                acUpdateEvent.Delta * 1000.0, pWaiting->CorpseReadyWaitMs);
            if (cKillReadiness == ActorNativeGuard::RemoteCorpseKillDecision::Defer)
                continue;
            if (cKillReadiness == ActorNativeGuard::RemoteCorpseKillDecision::FallbackTimeout)
            {
                spdlog::warn(
                    "Remote corpse {:X} (server {:X}) timed out after {:.0f} ms waiting for high-process/graph readiness "
                    "(process={}, level={}, middle={}, graph={}); applying fallback Kill()",
                    cFormId, cServerId, pWaiting->CorpseReadyWaitMs, cHasProcess, static_cast<int>(cProcessLevel),
                    cHasMiddleProcess, cHasReadyGraph);
            }
        }
        else
        {
            pWaiting->CorpseReadyWaitMs = 0.0;
        }
        if (cDeathOrder == ActorNativeGuard::DeathReconcileOrder::RespawnFirst)
        {
            bindings.ExecuteRemoteDeathState(cServerId, cEpoch, false, [](Actor* apActor) { apActor->Respawn(); });
            pActor = cResolvePendingActor();
            if (!pActor || !pActor->GetNiNode())
                continue;
        }

        // Reset clears values and equipment. Apply the snapshot after revival, delay lethal health until KillAfter,
        // and never drive remote essential NPCs or remote players to <= 0 HP via ForceActorValue (#645).
        // EVB-REV-CMB-01 F2: a living remote copy never receives the server's lethal mirror (AUD-CMB-01).
        const bool cProtectZeroHealth = ActorNativeGuard::ShouldClampNonOwnerLethalHealth(cSpawnRequest.IsDead, pActor->IsDead());
        pActor->SetActorValues(SanitizeActorValuesBeforeKill(cSpawnRequest.InitialActorValues, cProtectZeroHealth));
        pActor = cResolvePendingActor();
        if (!pActor || !pActor->GetNiNode())
            continue;

        {
            Lifecycle::NativeScope scope(Lifecycle::Operation::SetInventory, cServerId, cFormId, cEpoch, cBindingGen);
            pActor->SetActorInventory(cSpawnRequest.InventoryContent);
        }

        pActor = cResolvePendingActor();
        if (!pActor || !pActor->GetNiNode())
            continue;

        if (cHasFactions)
        {
            pActor->SetFactions(cSpawnRequest.FactionsContent);
            pActor = cResolvePendingActor();
            if (!pActor || !pActor->GetNiNode())
                continue;
        }

        if (ActorNativeGuard::ShouldApplyWeaponDraw(pActor->IsDead(), cSpawnRequest.IsDead))
        {
            if (!cSpawnRequest.ActionsToReplay.Actions.empty())
            {
                pActor->LoadAnimationVariables(cSpawnRequest.ActionsToReplay.Actions[0].Variables);
                pActor = cResolvePendingActor();
                if (!pActor)
                    continue;
            }

            m_weaponDrawUpdates[cFormId] = {cSpawnRequest.IsWeaponDrawn};
        }
        else
        {
            m_weaponDrawUpdates.erase(cFormId);
        }

        if (cDeathOrder == ActorNativeGuard::DeathReconcileOrder::KillAfter && !pActor->IsDead())
        {
            bindings.ExecuteRemoteDeathState(cServerId, cEpoch, true, [](Actor* apActor) { apActor->Kill(); });
            pActor = cResolvePendingActor();
            if (!pActor)
                continue;
        }

        if (pActor->IsVampireLord())
        {
            pActor->FixVampireLordModel();
            pActor = cResolvePendingActor();
            if (!pActor)
                continue;
        }

        const bool cIsDead = pActor->IsDead();
        auto& waiting = m_world.get<WaitingFor3D>(entity);
        Vector<NotifyEquipmentChanges> deferredEquipment;
        if (waiting.DeferredEquipmentOverflowed)
            spdlog::error("[Deferred] actor {:X} became ready after its equipment queue overflowed: equipment may be stale until the next authoritative snapshot", cFormId);
        else
            deferredEquipment = std::move(waiting.DeferredEquipment);
        m_world.remove<WaitingFor3D>(entity);

        spdlog::info("Applied 3D for actor, form id: {:X}, server id: {:X}, dead: {}", cFormId, cServerId, cIsDead);
        Lifecycle::Recorder::Get().Record(
            Lifecycle::Event::Ready3D, Lifecycle::Phase::Point, cServerId, cFormId, cEpoch, cIsDead ? 1u : 0u, 0, cBindingGen);

        for (const auto& equipment : deferredEquipment)
        {
            if (!cIsCurrentBinding() || m_world.all_of<WaitingFor3D>(entity))
                break;
            spdlog::info("[Deferred] replaying equipment change for actor {:X} (epoch {})", equipment.ServerId, equipment.OwnershipEpoch);
            m_dispatcher.trigger(equipment);
        }

        if (cIsCurrentBinding() && !m_world.all_of<WaitingFor3D>(entity))
            ProcessNewEntity(entity);
    }
}

void CharacterService::RunFactionsUpdates() const noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenSnapshots = 2000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenSnapshots)
        return;

    lastSendTimePoint = now;

    RequestFactionsChanges message;
    Vector<std::pair<entt::entity, Factions>> pendingFactionCaches;

    auto factionedActors = m_world.view<LocalComponent, CacheComponent, FormIdComponent>();
    for (auto entity : factionedActors)
    {
        auto& formIdComponent = factionedActors.get<FormIdComponent>(entity);
        auto& localComponent = factionedActors.get<LocalComponent>(entity);
        auto& cacheComponent = factionedActors.get<CacheComponent>(entity);

        const auto* pForm = TESForm::GetById(formIdComponent.Id);
        const auto* pActor = Cast<Actor>(pForm);
        if (!pActor)
            continue;

        // Check if cached factions and current factions are identical
        auto factions = pActor->GetFactions();

        if (cacheComponent.FactionsContent == factions)
            continue;

        // QA-DEF-03 (EVR-01 sibling): defer advancing cacheComponent.FactionsContent until
        // m_transport.Send(message) admits the packet.
        message.Changes[localComponent.Id] = factions;
        pendingFactionCaches.emplace_back(entity, std::move(factions));
    }

    if (!message.Changes.empty() && m_transport.Send(message))
    {
        for (auto& [entity, factions] : pendingFactionCaches)
        {
            if (m_world.valid(entity))
            {
                if (auto* pCache = m_world.try_get<CacheComponent>(entity))
                    pCache->FactionsContent = std::move(factions);
            }
        }
    }
}

void CharacterService::RunPendingOwnershipDeclines() noexcept
{
    if (m_pendingOwnershipDeclines.empty() || !m_transport.IsConnected())
        return;

    constexpr auto cRetryInterval = 250ms;
    const auto now = std::chrono::steady_clock::now();
    if (now - m_lastDeclineRetryTime < cRetryInterval)
        return;
    m_lastDeclineRetryTime = now;

    for (auto it = m_pendingOwnershipDeclines.begin(); it != m_pendingOwnershipDeclines.end();)
    {
        const uint32_t cServerId = it->first;
        const uint32_t cDeclinedEpoch = it->second;

        bool hasEntity = false;
        bool isLocalOwner = false;
        uint32_t currentEpoch = 0;

        for (const auto entity : m_world.view<LocalComponent>())
        {
            const auto& local = m_world.get<LocalComponent>(entity);
            if (local.Id == cServerId)
            {
                hasEntity = true;
                isLocalOwner = true;
                currentEpoch = local.OwnershipEpoch;
                break;
            }
        }
        if (!hasEntity)
        {
            for (const auto entity : m_world.view<RemoteComponent>())
            {
                const auto& remote = m_world.get<RemoteComponent>(entity);
                if (remote.Id == cServerId)
                {
                    hasEntity = true;
                    isLocalOwner = false;
                    currentEpoch = remote.OwnershipEpoch;
                    break;
                }
            }
        }

        if (!ActorNativeGuard::ShouldRetryPendingOwnershipDecline(hasEntity, isLocalOwner, currentEpoch, cDeclinedEpoch))
        {
            it = m_pendingOwnershipDeclines.erase(it);
            continue;
        }

        RequestOwnershipTransfer request{};
        request.ServerId = cServerId;
        request.OwnershipEpoch = cDeclinedEpoch;
        request.Reason = OwnershipReleaseReason::DeclineGrant;
        if (m_transport.Send(request))
            it = m_pendingOwnershipDeclines.erase(it);
        else
            ++it;
    }
}

void CharacterService::RunSpawnUpdates() const noexcept
{
    PlayerCharacter* pPlayer = PlayerCharacter::Get();
    if (!pPlayer || !pPlayer->parentCell || !pPlayer->parentCell->loadedCellData)
        return;

    const TES* pTES = TES::Get();
    const TESWorldSpace* pWorldSpace = pPlayer->GetWorldSpace();
    const bool cExterior = pWorldSpace != nullptr;
    if (cExterior && !pTES)
        return;

    const uint32_t cPlayerCellId = pPlayer->parentCell->formID;
    auto invisibleView = m_world.view<RemoteComponent, InterpolationComponent, RemoteAnimationComponent, WaitingFor3D>(entt::exclude<FormIdComponent>);
    Vector<entt::entity> entities(invisibleView.begin(), invisibleView.end());

    const auto playerCoords = cExterior ? GridCellCoords(pTES->centerGridX, pTES->centerGridY) : GridCellCoords{};

    for (const auto entity : entities)
    {
        if (!m_world.valid(entity))
            continue;

        const auto* pRemoteComp = m_world.try_get<RemoteComponent>(entity);
        const auto* pInterpComp = m_world.try_get<InterpolationComponent>(entity);
        auto* pWaiting = m_world.try_get<WaitingFor3D>(entity);
        if (!pRemoteComp || !pInterpComp || !pWaiting)
            continue;

        const glm::vec3 cTargetPos = pInterpComp->Position;
        const uint32_t cCachedRefId = pRemoteComp->CachedRefId;
        const GameId cEffectiveCellId = pWaiting->LastKnownCellId != GameId{} ? pWaiting->LastKnownCellId : pWaiting->SpawnRequest.CellId;
        const uint32_t cSpawnCellId = m_world.GetModSystem().GetGameId(cEffectiveCellId);
        const uint32_t cKnownWorldSpaceId = pWaiting->LastKnownWorldSpaceId != GameId{}
            ? m_world.GetModSystem().GetGameId(pWaiting->LastKnownWorldSpaceId)
            : 0u;
        const auto* pSpawnCell = cSpawnCellId != 0u ? Cast<TESObjectCELL>(TESForm::GetById(cSpawnCellId)) : nullptr;
        const uint32_t cResolvedSpawnCellWsId = (pSpawnCell && pSpawnCell->worldspace) ? pSpawnCell->worldspace->formID : 0u;

        const auto characterCoords = GridCellCoords::CalculateGridCellCoords(cTargetPos.x, cTargetPos.y);

        auto* pCachedActor = Cast<Actor>(TESForm::GetById(cCachedRefId));
        if (pCachedActor && ActorNativeGuard::IsTemporaryReferenceId(cCachedRefId))
        {
            // EVB-REV-BUG05-01 F1-R3-1: decide a shared temporary id for all pending claimants at once, independent of
            // iteration order; nobody keeps an actor that several pending entities claim.
            const auto* pCachedExtension = pCachedActor->GetExtension();
            auto pendingView = m_world.view<RemoteComponent>(entt::exclude<FormIdComponent>);
            const auto cDecision = ActorNativeGuard::ResolveCachedClaims(
                pendingView, [&pendingView](const entt::entity aClaim) -> uint32_t& { return pendingView.get<RemoteComponent>(aClaim).CachedRefId; },
                cCachedRefId, true, pCachedExtension && pCachedExtension->IsRemote());
            if (cDecision != ActorNativeGuard::CachedActorBinding::Bind)
            {
                spdlog::warn("Released the pending claims on cached form {:X} (server id {:X}); they will be recreated", cCachedRefId,
                             pRemoteComp->Id);
                if (cDecision == ActorNativeGuard::CachedActorBinding::ReleaseAndDelete)
                    CharacterService::DeleteTempActor(cCachedRefId);
                continue;
            }
        }
        if (cCachedRefId != 0u && !IsCachedSpawnActorUsableFor(m_world, entity, cCachedRefId, pCachedActor))
        {
            // EVB-REV-BUG05-01 F1: the cached actor is gone, no longer ours, or its id is claimed by another entity.
            spdlog::warn("Released stale cached form {:X} of pending remote server id {:X}", cCachedRefId, pRemoteComp->Id);
            m_world.get<RemoteComponent>(entity).CachedRefId = 0;
            continue;
        }
        const bool cUseDragonGrid = pCachedActor &&
            ActorNativeGuard::UseExtendedDragonGrid(pCachedActor->IsDragon(), pCachedActor->actorState.GetFlyState());
        const bool cInExteriorGrid = cExterior && GridCellCoords::IsCellInGridCell(characterCoords, playerCoords, cUseDragonGrid);
        const bool cInLoadedArea = cCachedRefId != 0
            ? (cExterior ? cInExteriorGrid : cSpawnCellId == cPlayerCellId)
            : ActorNativeGuard::ShouldSpawnDeferredRemoteActor(
                  cExterior, pWorldSpace ? pWorldSpace->formID : 0u, cPlayerCellId,
                  cKnownWorldSpaceId, pSpawnCell != nullptr, cResolvedSpawnCellWsId,
                  cSpawnCellId, cInExteriorGrid);
        if (cInLoadedArea)
        {
            uint32_t actorFormId = pCachedActor ? pCachedActor->formID : 0;
            if (!pCachedActor)
            {
                constexpr uint8_t kMaxDeferredCreateAttempts = 5;
                if (pWaiting->FailedCreateAttempts >= kMaxDeferredCreateAttempts)
                    continue;

                const uint32_t cDeferredServerId = pRemoteComp->Id;
                Actor* pCreated = CreateCharacterForEntity(entity);
                if (!pCreated)
                {
                    if (auto* pPostWaiting = m_world.try_get<WaitingFor3D>(entity))
                    {
                        if (++pPostWaiting->FailedCreateAttempts == kMaxDeferredCreateAttempts)
                            spdlog::warn(
                                "Deferred creation of remote actor with server id {:X} failed {} times; it stays hidden until the "
                                "server sends a new spawn for it",
                                cDeferredServerId, kMaxDeferredCreateAttempts);
                    }
                    continue;
                }

                if (auto* pPostWaiting = m_world.try_get<WaitingFor3D>(entity))
                    pPostWaiting->FailedCreateAttempts = 0;

                actorFormId = pCreated->formID;
                if (!m_world.valid(entity))
                    continue;
                if (auto* pPostRemote = m_world.try_get<RemoteComponent>(entity))
                    pPostRemote->CachedRefId = actorFormId;

                // Creation already positioned the new reference.
                continue;
            }

            Actor* pActor = Cast<Actor>(TESForm::GetById(actorFormId));
            PlayerCharacter* pCurPlayer = PlayerCharacter::Get();
            TESObjectCELL* pTargetCell = pCurPlayer ? pCurPlayer->parentCell : nullptr;
            if (!pActor || !pTargetCell || !pTargetCell->loadedCellData)
                continue;
            GamePtr<Actor> cachedRef(pActor);
            const uint32_t cPendingServerId = pRemoteComp->Id;
            // EVB-REV-BUG05-01 F1-R2-1: a cached temporary actor lost by MoveTo must not stay cached under a reused id.
            const auto cReleaseIfLost = [&]() noexcept -> bool {
                if (Cast<Actor>(TESForm::GetById(actorFormId)) == *cachedRef)
                    return false;
                if (m_world.valid(entity))
                {
                    if (auto* pRemote = m_world.try_get<RemoteComponent>(entity);
                        pRemote && ActorNativeGuard::ShouldReleaseLostSpawnCache(pRemote->CachedRefId, actorFormId))
                        pRemote->CachedRefId = 0;
                }
                spdlog::warn("Pending remote server id {:X} lost its cached actor {:X} during MoveTo; it will be recreated",
                             cPendingServerId, actorFormId);
                return true;
            };
            if (ActorNativeGuard::IsTemporaryReferenceId(actorFormId) && ConsumeLostSpawnFault())
            {
                CharacterService::DeleteTempActor(actorFormId);
                if (m_world.valid(entity))
                {
                    if (auto* pRemote = m_world.try_get<RemoteComponent>(entity);
                        pRemote && ActorNativeGuard::ShouldReleaseLostSpawnCache(pRemote->CachedRefId, actorFormId))
                        pRemote->CachedRefId = 0;
                }
                continue;
            }

            const auto* pPostInterp = m_world.try_get<InterpolationComponent>(entity);
            const glm::vec3 cFinalPos = pPostInterp ? pPostInterp->Position : cTargetPos;
            const glm::vec3 cDelta = cFinalPos - pActor->position;
            const float cDistSq = cDelta.x * cDelta.x + cDelta.y * cDelta.y + cDelta.z * cDelta.z;
            if (!ActorNativeGuard::ShouldSkipRedundantSameCellMoveTo(
                    pActor->parentCell == pTargetCell, pActor->GetNiNode() != nullptr,
                    pActor->actorState.GetSitSleepState(), cDistSq))
            {
                pActor->MoveTo(pTargetCell, cFinalPos);
                cReleaseIfLost();
            }
        }
    }
}

void CharacterService::RunExperienceUpdates() noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenSnapshots = 1000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenSnapshots)
        return;

    lastSendTimePoint = now;

    if (m_cachedExperience == 0.f)
        return;

    if (!World::Get().GetPartyService().IsInParty())
        return;

    SyncExperienceRequest message;
    message.Experience = m_cachedExperience;

    m_cachedExperience = 0.f;

    m_transport.Send(message);

    spdlog::debug("Sending over experience {}", message.Experience);
}

void CharacterService::ApplyCachedWeaponDraws(const UpdateEvent& acUpdateEvent) noexcept
{
    std::vector<uint32_t> toRemove{};

    for (auto& [cId, _] : m_weaponDrawUpdates)
    {
        auto& data = m_weaponDrawUpdates[cId];

        data.m_timer += acUpdateEvent.Delta;

        // Remote actors get 2 passes because Skyrim's weapon drawing is the most finnicky thing in existence.
        double maxTime = data.m_isFirstPass ? 0.5 : 2.0;
        if (data.m_timer <= maxTime)
            continue;

        Actor* pActor = Cast<Actor>(TESForm::GetById(cId));
        if (!pActor || pActor->IsDead() || !pActor->GetExtension()->IsRemote())
        {
            toRemove.push_back(cId);
            continue;
        }

        pActor->SetWeaponDrawnEx(data.m_drawWeapon);

        if (!data.m_isFirstPass)
            toRemove.push_back(cId);

        data.m_isFirstPass = false;
    }

    for (uint32_t id : toRemove)
        m_weaponDrawUpdates.erase(id);
}
