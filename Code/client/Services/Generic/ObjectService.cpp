#include <Services/ObjectService.h>

#include <World.h>
#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/CellChangeEvent.h>
#include <Events/ActivateEvent.h>
#include <Events/LockChangeEvent.h>
#include <Events/ScriptAnimationEvent.h>
#include <Messages/ServerTimeSettings.h>
#include <Messages/AssignObjectsRequest.h>
#include <Messages/AssignObjectsResponse.h>
#include <Messages/ActivateRequest.h>
#include <Messages/NotifyActivate.h>
#include <Messages/LockChangeRequest.h>
#include <Messages/NotifyLockChange.h>
#include <Messages/ScriptAnimationRequest.h>
#include <Messages/NotifyScriptAnimation.h>
#include <Messages/EnvironmentalHitRequest.h>
#include <Messages/NotifyEnvironmentalHit.h>
#include <Protocol.h>
#include <Services/RunnerService.h>
#include <Services/TransportService.h>
#include <Games/ActorExtension.h>

#include <PlayerCharacter.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/BGSEncounterZone.h>
#include <Forms/TESFaction.h>
#include <Games/TES.h>

#include <inttypes.h>

ObjectService::ObjectService(World& aWorld, entt::dispatcher& aDispatcher, TransportService& aTransport)
    : m_world(aWorld)
    , m_transport(aTransport)
{
    m_disconnectedConnection = aDispatcher.sink<DisconnectedEvent>().connect<&ObjectService::OnDisconnected>(this);
    m_cellChangeConnection = aDispatcher.sink<CellChangeEvent>().connect<&ObjectService::OnCellChange>(this);
    m_onActivateConnection = aDispatcher.sink<ActivateEvent>().connect<&ObjectService::OnActivate>(this);
    m_activateConnection = aDispatcher.sink<NotifyActivate>().connect<&ObjectService::OnActivateNotify>(this);
    m_lockChangeConnection = aDispatcher.sink<LockChangeEvent>().connect<&ObjectService::OnLockChange>(this);
    m_lockChangeNotifyConnection = aDispatcher.sink<NotifyLockChange>().connect<&ObjectService::OnLockChangeNotify>(this);
    m_assignObjectConnection = aDispatcher.sink<AssignObjectsResponse>().connect<&ObjectService::OnAssignObjectsResponse>(this);
    m_scriptAnimationConnection = aDispatcher.sink<ScriptAnimationEvent>().connect<&ObjectService::OnScriptAnimationEvent>(this);
    m_scriptAnimationNotifyConnection = aDispatcher.sink<NotifyScriptAnimation>().connect<&ObjectService::OnNotifyScriptAnimation>(this);
    m_environmentalHitNotifyConnection = aDispatcher.sink<NotifyEnvironmentalHit>().connect<&ObjectService::OnEnvironmentalHitNotify>(this);

    EventDispatcherManager::Get()->activateEvent.RegisterSink(this);
#if !defined(TP_SKYRIM_1_6_1170)
    // The TESHitEvent layout and its dispatcher are verified for Skyrim SE 1.7.104.0 only.
    EventDispatcherManager::Get()->hitEvent.RegisterSink(this);
    EventDispatcherManager::Get()->destructionStageChangedEventDispatcher.RegisterSink(this);
#endif
}

bool IsPlayerHome(const TESObjectCELL* pCell) noexcept
{
    if (pCell && pCell->loadedCellData && pCell->loadedCellData->encounterZone)
    {
        // Only return true if cell has the NoResetZone encounter zone
        if (pCell->loadedCellData->encounterZone->formID == 0xf90b1)
        {
            switch (pCell->formID)
            {
            case 0xeec55: // one known exception: Sinderion's Field Lab
                return false;
            default: return true;
            }
        }
    }

    return false;
}

// Find each loaded faction's containers for a jailed player's belongings and stolen items.
// Do not sync them: each player's items must stay separate (#700).
// Only compare the container pointers; never read through them.
Set<const TESObjectREFR*> GetPlayerStashContainers() noexcept
{
    Set<const TESObjectREFR*> containers{};

    ModManager* pModManager = ModManager::Get();
    if (!pModManager)
        return containers;

    for (const TESFaction* pFaction : pModManager->factions)
    {
        if (!pFaction)
            continue;

        if (pFaction->crimeData.playerInventoryContainer)
            containers.insert(pFaction->crimeData.playerInventoryContainer);

        if (pFaction->crimeData.stolenGoodsContainer)
            containers.insert(pFaction->crimeData.stolenGoodsContainer);
    }

    return containers;
}

bool ShouldSyncObject(const TESObjectREFR* apObject, const Set<const TESObjectREFR*>& acPlayerStashContainers) noexcept
{
    if (!apObject)
        return false;

    if (acPlayerStashContainers.contains(apObject))
        return false;

    // Quest chests that take the player's whole inventory without going through faction crime data.
    switch (apObject->formID)
    {
    case 0x39CF1: // Don't sync the chest in the "Diplomatic Immunity" quest
        return false;
    case 0x3EF03: // ...as well as in the "No One Escapes Cidhna Mine" quest
        return false;
    default:
        return true;
    }
}

void ObjectService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    // Roots, ledgers and budgets belong to one session.
    m_pendingRoots.Reset();
    m_nativeHits.Reset();
    m_replayedTargets.Reset();
    m_environmentalHitLimiter.Reset();

    // Clear stale server object bindings so reconnecting to a new session cannot route container deltas
    // to an unrelated FormId when ServerIds are reused.
    const auto view = m_world.view<ObjectComponent>();
    const Vector<entt::entity> entities(view.begin(), view.end());
    for (const auto entity : entities)
    {
        if (m_world.valid(entity))
            m_world.destroy(entity);
    }
}

void ObjectService::OnCellChange(const CellChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    PlayerCharacter* pPlayer = PlayerCharacter::Get();
    TESObjectCELL* pCell = pPlayer->parentCell;

    // Player homes should not be synced, so that chest contents,
    // which are often used as storage, are never accidentally wiped.
    if (!World::Get().GetServerSettings().SyncPlayerHomes && IsPlayerHome(pCell))
        return;

    GameId cellId{};
    if (!m_world.GetModSystem().GetServerModId(pCell->formID, cellId))
    {
        spdlog::error("Server cell id not found for cell form id {:X}", pCell->formID);
        return;
    }

    GameId worldSpaceId{};
    if (TESWorldSpace* pWorldSpace = pPlayer->GetWorldSpace())
    {
        if (!m_world.GetModSystem().GetServerModId(pWorldSpace->formID, worldSpaceId))
        {
            spdlog::error("Server world space id not found for world space form id {:X}", pWorldSpace->formID);
            return;
        }
    }

    Vector<FormType> formTypes = {FormType::Container, FormType::Door};
    // Door seemed to be at the wrong form id (29, now 32), verify this.
    Vector<TESObjectREFR*> objects = pCell->GetRefsByFormTypes(formTypes);

    constexpr size_t kMaxAssignObjectsPerMessage = 255;
    AssignObjectsRequest request{};

    const Set<const TESObjectREFR*> playerStashContainers = GetPlayerStashContainers();

    for (TESObjectREFR* pObject : objects)
    {
        if (!ShouldSyncObject(pObject, playerStashContainers))
        {
            spdlog::warn("Excluding sync for {:X}", pObject->formID);
            continue;
        }

        ObjectData objectData{};
        objectData.CellId = cellId;
        objectData.WorldSpaceId = worldSpaceId;
        objectData.CurrentCoords = GridCellCoords::CalculateGridCellCoords(pObject->position.x, pObject->position.y);

        if (!m_world.GetModSystem().GetServerModId(pObject->formID, objectData.Id))
        {
            spdlog::error("Server form id not found for object with form id {:X}", pObject->formID);
            continue;
        }

        if (Lock* pLock = pObject->GetLock())
        {
            objectData.CurrentLockData.IsLocked = pLock->IsLocked();
            objectData.CurrentLockData.LockLevel = pLock->lockLevel;
        }

        const bool cIsContainer = pObject->baseForm && pObject->baseForm->formType == FormType::Container;
        objectData.IsContainer = cIsContainer;
        if (cIsContainer)
            objectData.CurrentInventory = pObject->GetInventory();

        request.Objects.push_back(objectData);
        if (request.Objects.size() >= kMaxAssignObjectsPerMessage)
        {
            m_transport.Send(request);
            request.Objects.clear();
        }
    }

    if (!request.Objects.empty())
        m_transport.Send(request);
}

void ObjectService::OnAssignObjectsResponse(const AssignObjectsResponse& acMessage) noexcept
{
    for (const ObjectData& objectData : acMessage.Objects)
    {
        const uint32_t cObjectId = World::Get().GetModSystem().GetGameId(objectData.Id);
        TESObjectREFR* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
        if (!pObject)
        {
            spdlog::error("Object not found for form id {:X}", objectData.Id);
            continue;
        }

        const bool cLocalIsContainer = pObject->baseForm && pObject->baseForm->formType == FormType::Container;
        CreateObjectEntity(pObject->formID, objectData.ServerId, cLocalIsContainer);

        if (objectData.IsSenderFirst)
            continue;

        if (objectData.CurrentLockData != LockData{})
        {
            Lock* pLock = pObject->GetLock();

            if (!pLock)
            {
                pLock = pObject->CreateLock();
                if (!pLock)
                    continue;
            }

            pLock->lockLevel = objectData.CurrentLockData.LockLevel;
            pLock->SetLock(objectData.CurrentLockData.IsLocked);
            pObject->LockChange();
        }

        if (pObject->baseForm && pObject->baseForm->formType == FormType::Container)
        {
            Inventory currentInventory = pObject->GetInventory();
            if (!currentInventory.MatchesSnapshot(objectData.CurrentInventory))
            {
                if (currentInventory.ContainsQuestItems())
                    pObject->SetInventoryRetainingQuestItems(currentInventory, objectData.CurrentInventory);
                else
                    pObject->SetInventory(objectData.CurrentInventory);
            }
        }
    }
}

entt::entity ObjectService::CreateObjectEntity(const uint32_t acFormId, const uint32_t acServerId, const bool aIsContainer) noexcept
{
    const auto view = m_world.view<FormIdComponent, ObjectComponent>();

    entt::entity byServer = entt::null;
    entt::entity byForm = entt::null;
    for (const auto entity : view)
    {
        if (view.get<ObjectComponent>(entity).Id == acServerId)
            byServer = entity;
        if (view.get<FormIdComponent>(entity).Id == acFormId)
            byForm = entity;
    }

    if (byServer != entt::null)
    {
        if (byForm != entt::null && byForm != byServer)
            m_world.destroy(byForm);
        auto& form = m_world.get<FormIdComponent>(byServer);
        if (form.Id != acFormId)
        {
            form.Id = acFormId;
            m_world.get<ObjectComponent>(byServer) = ObjectComponent(acServerId, aIsContainer);
        }
        else
        {
            m_world.get<ObjectComponent>(byServer).IsContainer = aIsContainer;
        }
        return byServer;
    }

    if (byForm != entt::null)
    {
        m_world.get<ObjectComponent>(byForm) = ObjectComponent(acServerId, aIsContainer);
        return byForm;
    }

    entt::entity entity = m_world.create();
    spdlog::info("Created object entity, server id: {:X}, form id {:X}", acServerId, acFormId);

    m_world.emplace<FormIdComponent>(entity, acFormId);
    m_world.emplace<ObjectComponent>(entity, acServerId, aIsContainer);

    return entity;
}

void ObjectService::OnActivate(const ActivateEvent& acEvent) noexcept
{
    TESObjectREFR* pObject = Cast<TESObjectREFR>(TESForm::GetById(acEvent.ObjectFormId));
    Actor* pActivator = Cast<Actor>(TESForm::GetById(acEvent.ActivatorFormId));
    if (!pObject || !pActivator)
        return;

    if (acEvent.ActivateFlag)
    {
        TESBoundObject* pObjectToGet = acEvent.ObjectToGetFormId != 0 ? Cast<TESBoundObject>(TESForm::GetById(acEvent.ObjectToGetFormId)) : nullptr;
        pObject->Activate(pActivator, acEvent.Unk1, pObjectToGet, acEvent.Count, acEvent.DefaultProcessing);
    }

    if (!m_transport.IsConnected())
        return;

    if (Lock* pLock = pObject->GetLock())
    {
        if (pLock->flags & 0xFF)
            return;
    }

    ActivateRequest request;

    if (!m_world.GetModSystem().GetServerModId(pObject->formID, request.Id))
    {
        spdlog::error("Server form id not found for object form id {:X}", pObject->formID);
        return;
    }

    TESObjectCELL* pCell = pObject->GetParentCellEx();
    if (!pCell)
    {
        spdlog::error("Activated object has no parent cell: {:X}", pObject->formID);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pCell->formID, request.CellId))
    {
        spdlog::error("Server cell id not found for cell form id {:X}", pCell->formID);
        return;
    }

    auto view = m_world.view<FormIdComponent>();
    const auto pEntity = std::find_if(std::begin(view), std::end(view), [id = pActivator->formID, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });

    if (pEntity == std::end(view))
    {
        // spdlog::error("Activator entity not found for form id {:X}", acEvent.pActivator->formID);
        return;
    }

    std::optional<uint32_t> serverIdRes = Utils::GetServerId(*pEntity);
    if (!serverIdRes.has_value())
        return;

    request.ActivatorId = serverIdRes.value();
    request.PreActivationOpenState = acEvent.PreActivationOpenState;

    m_transport.Send(request);
}

void ObjectService::OnActivateNotify(const NotifyActivate& acMessage) noexcept
{
    Actor* pActor = Utils::GetByServerId<Actor>(acMessage.ActivatorId);
    if (!pActor)
    {
        spdlog::error("{}: could not find actor server id {:X}", __FUNCTION__, acMessage.ActivatorId);
        return;
    }

    const uint32_t cObjectId = World::Get().GetModSystem().GetGameId(acMessage.Id);
    TESObjectREFR* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
    if (!pObject)
    {
        spdlog::error("Failed to retrieve object to activate.");
        return;
    }

    if (pObject->baseForm && pObject->baseForm->formType == FormType::Door)
    {
        auto remotePreActivationState = static_cast<TESObjectREFR::OpenState>(acMessage.PreActivationOpenState);
        TESObjectREFR::OpenState localState = pObject->GetOpenState();

        if (remotePreActivationState != localState)
        {
            // The doors are unsynced at this point. If we'll Activate the one on our side
            // it'll just continue to be unsynced (open remotely, closed locally and vice versa)
            return;
        }
    }

    // unsure if these flags are the best, but these are passed with the papyrus Activate fn
    // might be an idea to have the client send the flags through NotifyActivate
    pObject->Activate(pActor, 0, nullptr, 1, 0);
}

void ObjectService::OnLockChange(const LockChangeEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    LockChangeRequest request;

    if (!m_world.GetModSystem().GetServerModId(acEvent.FormId, request.Id))
    {
        spdlog::error("Server form id for lock object not found, form id: {:X}", acEvent.FormId);
        return;
    }

    const auto* const pObject = Cast<TESObjectREFR>(TESForm::GetById(acEvent.FormId));
    if (!pObject)
        return;

    TESObjectCELL* pCell = pObject->GetParentCellEx();
    if (!pCell)
    {
        spdlog::error("Activated object has no parent cell: {:X}", pObject->formID);
        return;
    }

    if (!m_world.GetModSystem().GetServerModId(pCell->formID, request.CellId))
    {
        spdlog::error("Server cell id for cell not found, cell form id: {:X}", pCell->formID);
        return;
    }

    request.IsLocked = acEvent.IsLocked;
    request.LockLevel = acEvent.LockLevel;

    m_transport.Send(request);
}

void ObjectService::OnLockChangeNotify(const NotifyLockChange& acMessage) noexcept
{
    const auto cObjectId = World::Get().GetModSystem().GetGameId(acMessage.Id);
    if (cObjectId == 0)
    {
        spdlog::error("Failed to retrieve object id to (un)lock.");
        return;
    }

    auto* pObject = Cast<TESObjectREFR>(TESForm::GetById(cObjectId));
    if (!pObject)
    {
        spdlog::error("Failed to retrieve object to (un)lock.");
        return;
    }

    auto* pLock = pObject->GetLock();

    if(!acMessage.IsLocked)
    {
        if (!pLock || !pLock->IsLocked())
            return;
    }

    if (!pLock && acMessage.IsLocked)
    {
        pLock = pObject->CreateLock();
        if (!pLock)
        {
            spdlog::error("Failed to create lock for object form id {:X}", pObject->formID);
            return;
        }
    }

    pLock->lockLevel = acMessage.LockLevel;
    pLock->SetLock(acMessage.IsLocked);
    pObject->LockChange();
}

void ObjectService::OnScriptAnimationEvent(const ScriptAnimationEvent& acEvent) noexcept
{
    if (!m_transport.IsConnected())
        return;

    ScriptAnimationRequest request{};
    request.FormID = acEvent.FormID;
    request.Animation = acEvent.Animation;
    request.EventName = acEvent.EventName;

    m_transport.Send(request);
}

void ObjectService::OnNotifyScriptAnimation(const NotifyScriptAnimation& acMessage) noexcept
{
    if (acMessage.FormID == 0)
        return;

    auto* pForm = TESForm::GetById(acMessage.FormID);
    auto* pObject = Cast<TESObjectREFR>(pForm);

    if (!pObject)
    {
        spdlog::error("Failed to fetch notify script animation object, form id: {:X}", acMessage.FormID);
        return;
    }

    BSFixedString eventName(acMessage.EventName.c_str());
    if (acMessage.Animation == String{})
    {
        pObject->PlayAnimation(&eventName);
    }
    else
    {
        BSFixedString animation(acMessage.Animation.c_str());
        pObject->PlayAnimationAndWait(&animation, &eventName);
    }
}

BSTEventResult ObjectService::OnEvent(const TESActivateEvent* acEvent, const EventDispatcher<TESActivateEvent>* aDispatcher)
{
#if ENVIRONMENT_DEBUG
    auto view = m_world.view<ObjectComponent>();

    const auto itor = std::find_if(std::begin(view), std::end(view), [id = acEvent->object->formID, view](entt::entity entity) { return view.get<ObjectComponent>(entity).Id == id; });

    if (itor == std::end(view))
    {
        AddObjectComponent(acEvent->object);
    }
#endif

    return BSTEventResult::kOk;
}

#if !defined(TP_SKYRIM_1_6_1170)
namespace
{
// Set only while this client replays a remote root hit into its own dispatcher, so that its own sink never echoes it.
thread_local bool t_replayingEnvironmentalHit = false;

struct ScopedReplayFlag
{
    ScopedReplayFlag() noexcept { t_replayingEnvironmentalHit = true; }
    ~ScopedReplayFlag() noexcept { t_replayingEnvironmentalHit = false; }
    ScopedReplayFlag(const ScopedReplayFlag&) = delete;
    ScopedReplayFlag& operator=(const ScopedReplayFlag&) = delete;
};

// Source kinds the engine itself accepts for a direct hit (enchantment, spell, ingredient, weapon, potion); a root hit is
// always one of these. An explosion or hazard is a consequence of the chain and is never a root.
bool IsRootSourceType(const FormType aType) noexcept
{
    return aType == FormType::Enchantment || aType == FormType::Spell || aType == FormType::Ingredient || aType == FormType::Weapon ||
           aType == FormType::Alchemy;
}

uint64_t SteadyNowMs() noexcept
{
    return GetTickCount64();
}

// A saturated queue refuses every event; log the first and then one in 256 so the log is not flooded.
void LogRefusedEnvironmentalEvent(const char* apKind, const uint32_t aFormId) noexcept
{
    static std::atomic<uint32_t> s_refused{0};
    const uint32_t cCount = s_refused.fetch_add(1, std::memory_order_relaxed);
    if ((cCount & 0xFF) == 0)
        spdlog::warn("environmental_hit {} event dropped: runner queue refused {:08X} ({} refused so far)", apKind, aFormId, cCount + 1);
}

// Resolves a relayed source or projectile and refuses anything that is not the kind of form a direct hit can carry.
uint32_t ResolveRelayedForm(ModSystem& aModSystem, const GameId& acId, const bool aProjectile) noexcept
{
    if (acId == GameId{})
        return 0;
    const uint32_t cFormId = aModSystem.GetGameId(acId);
    const TESForm* pForm = cFormId != 0 ? TESForm::GetById(cFormId) : nullptr;
    if (!pForm)
    {
        spdlog::warn("environmental_hit relayed form {:x}:{:x} does not resolve, replaying without it", acId.ModId, acId.BaseId);
        return 0;
    }
    const bool cValid = aProjectile ? pForm->formType == FormType::Projectile : IsRootSourceType(pForm->formType);
    if (!cValid)
    {
        spdlog::warn("environmental_hit relayed form {:08X} has type {} which a direct hit cannot carry, replaying without it", cFormId,
                     static_cast<uint32_t>(pForm->formType));
        return 0;
    }
    return cFormId;
}
} // namespace

BSTEventResult ObjectService::OnEvent(const TESHitEvent* apEvent, const EventDispatcher<TESHitEvent>*)
{
    if (m_engineSinksDetached.load(std::memory_order_acquire) || t_replayingEnvironmentalHit || !apEvent || !apEvent->hit)
        return BSTEventResult::kOk;

    // Actor hits are handled by the combat pipeline; only world objects are roots of an environmental chain.
    if (apEvent->hit->formType == Actor::Type)
        return BSTEventResult::kOk;

    // Native references are retained for the duration of this callback only: copy scalars, decide on the main thread.
    const bool cQueued = m_world.GetRunner().QueueForSession(
        [this, cTarget = apEvent->hit->formID, cAttacker = apEvent->hitter ? apEvent->hitter->formID : 0u, cSource = apEvent->SourceFormId,
         cProjectile = apEvent->ProjectileFormId, cFlags = apEvent->Flags, cHitMs = SteadyNowMs()]() { OnEnvironmentalHit(cTarget, cAttacker, cSource, cProjectile, cFlags, cHitMs); });
    if (!cQueued)
        LogRefusedEnvironmentalEvent("hit", apEvent->hit->formID);

    return BSTEventResult::kOk;
}

BSTEventResult ObjectService::OnEvent(const TESDestructionStageChangedEvent* apEvent, const EventDispatcher<TESDestructionStageChangedEvent>*)
{
    // Only a stage that advances confirms a root. Stage changes are rare, so every one is queued with its tick: whether the
    // hit or the stage reaches the main thread first, the pending table pairs them.
    if (m_engineSinksDetached.load(std::memory_order_acquire) || !apEvent || !apEvent->pReference ||
        static_cast<int32_t>(apEvent->CurrentStage) <= static_cast<int32_t>(apEvent->OldStage))
        return BSTEventResult::kOk;

    if (!m_world.GetRunner().QueueForSession([this, cReference = apEvent->pReference->formID, cStageMs = SteadyNowMs()]() { OnDestructionStage(cReference, cStageMs); }))
        LogRefusedEnvironmentalEvent("stage", apEvent->pReference->formID);
    return BSTEventResult::kOk;
}

void ObjectService::OnEnvironmentalHit(const uint32_t aTargetId, const uint32_t aAttackerId, const uint32_t aSourceId, const uint32_t aProjectileId, const uint8_t aFlags,
                                       const uint64_t aHitMs) noexcept
{
    auto* pTarget = Cast<TESObjectREFR>(TESForm::GetById(aTargetId));
    if (!pTarget || pTarget->formType == Actor::Type)
        return;

    // Any native hit, whoever landed it, starts the local chain within about 0.1 s: remember it for the settle window so that
    // a relayed copy of the same root is not replayed on top of it. After the window the stage decides.
    m_nativeHits.Note(aTargetId, aHitMs);

    if (aAttackerId == 0 || !m_transport.IsOnline() || (m_transport.GetCapabilities() & kCapEnvironmentalHit) == 0)
        return;

    auto* pAttacker = Cast<Actor>(TESForm::GetById(aAttackerId));
    if (!pAttacker)
        return;

    // Only the client that simulates the attacker reports the hit. A hit by a remote actor (for instance a relayed arrow
    // that landed natively on this client) is the replica of what its owner reports.
    const auto* pAttackerExtension = pAttacker->GetExtension();
    if (!pAttackerExtension || pAttackerExtension->IsRemote() || (!pAttackerExtension->IsLocalPlayer() && !pAttackerExtension->IsLocal()))
        return;

    const TESForm* pSource = aSourceId != 0 ? TESForm::GetById(aSourceId) : nullptr;
    if (pSource && !IsRootSourceType(pSource->formType))
        return;

    PendingRoot confirmed{};
    const PendingRoot cRoot{aAttackerId, aSourceId, aProjectileId, EnvironmentalHit::SanitizeFlags(aFlags)};
    switch (m_pendingRoots.Park(aTargetId, cRoot, aHitMs, SteadyNowMs(), confirmed))
    {
    case EnvironmentalHit::PendingRootTable<PendingRoot>::Outcome::Confirmed:
        // The stage change was dispatched before this hit task ran.
        ReportEnvironmentalHit(aTargetId, confirmed);
        break;
    case EnvironmentalHit::PendingRootTable<PendingRoot>::Outcome::Refused:
        spdlog::warn("environmental_hit dropped: {} roots are waiting for a stage change", m_pendingRoots.PendingCount());
        break;
    case EnvironmentalHit::PendingRootTable<PendingRoot>::Outcome::Parked:
        break;
    }
}

void ObjectService::OnDestructionStage(const uint32_t aReferenceId, const uint64_t aStageMs) noexcept
{
    PendingRoot confirmed{};
    if (m_pendingRoots.OnStage(aReferenceId, aStageMs, SteadyNowMs(), confirmed))
        ReportEnvironmentalHit(aReferenceId, confirmed);
}

void ObjectService::ReportEnvironmentalHit(const uint32_t aTargetId, const PendingRoot& acRoot) noexcept
{
    if (!m_transport.IsOnline() || (m_transport.GetCapabilities() & kCapEnvironmentalHit) == 0)
        return;

    auto* pTarget = Cast<TESObjectREFR>(TESForm::GetById(aTargetId));
    auto* pAttacker = Cast<Actor>(TESForm::GetById(acRoot.Attacker));
    if (!pTarget || !pAttacker)
    {
        spdlog::info("environmental_hit not sent: target {:08X} or attacker {:08X} is gone", aTargetId, acRoot.Attacker);
        return;
    }

    // The cheap per-target budget runs before any lookup.
    if (!m_environmentalHitLimiter.TryAdmit(aTargetId, SteadyNowMs()))
    {
        spdlog::info("environmental_hit not sent: target {:08X} is over its budget", aTargetId);
        return;
    }

    EnvironmentalHitRequest request;
    ModSystem& modSystem = m_world.GetModSystem();
    // Dynamic references (0xFF prefix) carry the reserved mod id and cannot be named by a peer.
    if (!modSystem.GetServerModId(pTarget->formID, request.Target) || request.Target.ModId == UINT32_MAX)
    {
        spdlog::info("environmental_hit not sent: target {:08X} has no persistent server id", aTargetId);
        return;
    }

    TESObjectCELL* pCell = pTarget->GetParentCellEx();
    if (!pCell || !modSystem.GetServerModId(pCell->formID, request.CellId))
    {
        spdlog::info("environmental_hit not sent: target {:08X} has no persistent cell", aTargetId);
        return;
    }

    const auto view = m_world.view<FormIdComponent>();
    const auto pEntity = std::find_if(std::begin(view), std::end(view), [id = pAttacker->formID, view](entt::entity entity) { return view.get<FormIdComponent>(entity).Id == id; });
    if (pEntity == std::end(view))
    {
        spdlog::info("environmental_hit not sent: attacker {:08X} has no entity", acRoot.Attacker);
        return;
    }
    const std::optional<uint32_t> cAttackerServerId = Utils::GetServerId(*pEntity);
    if (!cAttackerServerId.has_value())
    {
        spdlog::info("environmental_hit not sent: attacker {:08X} has no server id", acRoot.Attacker);
        return;
    }

    request.AttackerId = cAttackerServerId.value();
    if (acRoot.Source != 0)
        modSystem.GetServerModId(acRoot.Source, request.Source);
    if (acRoot.Projectile != 0)
        modSystem.GetServerModId(acRoot.Projectile, request.Projectile);
    request.Flags = acRoot.Flags;

    spdlog::info("environmental_hit send target={:08X} attacker={:08X} server_attacker={:X} source={:08X} projectile={:08X} stage={}", pTarget->formID,
                 pAttacker->formID, request.AttackerId, acRoot.Source, acRoot.Projectile, pTarget->GetCurrentDestructionStage());
    m_transport.Send(request);
}

void ObjectService::OnEnvironmentalHitNotify(const NotifyEnvironmentalHit& acMessage) noexcept
{
    ModSystem& modSystem = m_world.GetModSystem();

    Actor* pAttacker = Utils::GetByServerId<Actor>(acMessage.AttackerId);
    if (!pAttacker || !pAttacker->GetExtension() || !pAttacker->GetExtension()->IsRemote())
    {
        spdlog::warn("environmental_hit ignored: attacker server id {:X} is not a remote actor on this client", acMessage.AttackerId);
        return;
    }

    const uint32_t cTargetId = modSystem.GetGameId(acMessage.Target);
    auto* pTarget = cTargetId != 0 ? Cast<TESObjectREFR>(TESForm::GetById(cTargetId)) : nullptr;
    if (!pTarget || pTarget->formType == Actor::Type)
    {
        spdlog::warn("environmental_hit ignored: target {:x}:{:x} is not a world object on this client", acMessage.Target.ModId, acMessage.Target.BaseId);
        return;
    }

    // The target must be loaded in the cell this client occupies, otherwise the replay would run against unloaded state.
    const PlayerCharacter* pPlayer = PlayerCharacter::Get();
    TESObjectCELL* pCell = pTarget->GetParentCellEx();
    if (!pPlayer || !pCell || pCell != pPlayer->GetParentCellEx())
    {
        spdlog::info("environmental_hit ignored: target {:08X} is not in the player's cell", pTarget->formID);
        return;
    }

    // A native hit on this client (the replica of a relayed arrow, or a second shooter) already drives the local chain.
    const uint64_t cNow = SteadyNowMs();
    if (m_nativeHits.WasRecent(pTarget->formID, cNow, EnvironmentalHit::kNativeHitSettleMs))
    {
        spdlog::info("environmental_hit skipped: target {:08X} was hit natively on this client a moment ago", pTarget->formID);
        return;
    }
    if (m_replayedTargets.WasRecent(pTarget->formID, cNow, EnvironmentalHit::kTargetCooldownMs))
    {
        spdlog::info("environmental_hit skipped: target {:08X} was already replayed", pTarget->formID);
        return;
    }

    // Idempotence: a root is replayed only onto an intact target. A target that already advanced was reached by its own
    // chain or by an earlier replay.
    const int32_t cStage = pTarget->GetCurrentDestructionStage();
    if (!EnvironmentalHit::IsIntactStage(cStage))
    {
        spdlog::info("environmental_hit skipped: target {:08X} already at stage {}", pTarget->formID, cStage);
        return;
    }

    TESHitEvent hit{};
    hit.hit = pTarget;
    hit.hitter = pAttacker;
    hit.SourceFormId = ResolveRelayedForm(modSystem, acMessage.Source, false);
    hit.ProjectileFormId = ResolveRelayedForm(modSystem, acMessage.Projectile, true);
    hit.Flags = EnvironmentalHit::SanitizeFlags(acMessage.Flags);

    spdlog::info("environmental_hit replay target={:08X} attacker={:08X} source={:08X} projectile={:08X} stage={}", pTarget->formID, pAttacker->formID,
                 hit.SourceFormId, hit.ProjectileFormId, cStage);

    // A second relay of the same root (retransmission, two reporters) must find the target marked.
    m_replayedTargets.Note(pTarget->formID, cNow);

    // Both references are held by this scope for the whole synchronous dispatch; the scripts attached to the target run
    // as they would for a native hit, with the remote actor as the aggressor, and the chain that follows is local.
    {
        const ScopedReplayFlag cReplaying;
        EventDispatcherManager::Get()->SendHitEvent(hit);
    }
}
#else
BSTEventResult ObjectService::OnEvent(const TESHitEvent*, const EventDispatcher<TESHitEvent>*)
{
    return BSTEventResult::kOk;
}

BSTEventResult ObjectService::OnEvent(const TESDestructionStageChangedEvent*, const EventDispatcher<TESDestructionStageChangedEvent>*)
{
    return BSTEventResult::kOk;
}

void ObjectService::OnEnvironmentalHit(uint32_t, uint32_t, uint32_t, uint32_t, uint8_t, uint64_t) noexcept
{
}

void ObjectService::OnDestructionStage(uint32_t, uint64_t) noexcept
{
}

void ObjectService::ReportEnvironmentalHit(uint32_t, const PendingRoot&) noexcept
{
}

void ObjectService::OnEnvironmentalHitNotify(const NotifyEnvironmentalHit&) noexcept
{
}
#endif
