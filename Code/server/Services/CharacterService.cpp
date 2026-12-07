#include <Services/CharacterService.h>
#include <Components.h>
#include <GameServer.h>
#include <World.h>

#include <Events/CharacterSpawnedEvent.h>
#include <Events/CharacterExteriorCellChangeEvent.h>
#include <Events/CharacterInteriorCellChangeEvent.h>
#include <Events/PlayerEnterWorldEvent.h>
#include <Events/UpdateEvent.h>
#include <Events/CharacterRemoveEvent.h>
#include <Events/OwnershipTransferEvent.h>
#include <Events/PlayerPartyChangedEvent.h>

#include <Game/OwnerView.h>

#include <Messages/AssignCharacterRequest.h>
#include <Messages/AssignCharacterResponse.h>
#include <Messages/ServerReferencesMoveRequest.h>
#include <Messages/ClientReferencesMoveRequest.h>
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

#include <Setting.h>
#include <OwnershipEpoch.h>
#include <QuestEntityRegistry.h>
#include <DynamicAdoption.h>
namespace
{
Console::Setting bEnableXpSync{"Gameplay:bEnableXpSync", "Syncs combat XP within the party", true};
Console::Setting bEnableExperimentalCorpseDormancy{
    "Gameplay:bEnableExperimentalCorpseDormancy",
    "(Experimental, ADR-0015) Preserve confirmed persistent corpses and remaining loot when no owner remains",
    false};
Console::Setting uCorpseDormancyLifetimeSec{
    "Gameplay:uCorpseDormancyLifetimeSec",
    "(Experimental, ADR-0015) Lifetime in seconds for dormant corpse records (1..86400)",
    1800u};

Dormancy::Identity MakeDormancyIdentity(const GameId aReferenceId, const QuestOriginComponent* apOrigin) noexcept
{
    Dormancy::Identity id{};
    id.Reference = aReferenceId;
    if (apOrigin)
    {
        id.Generation = apOrigin->Generation;
        id.QuestAliasId = apOrigin->AliasId;
        id.QuestId = apOrigin->QuestId;
        id.QuestInstance = apOrigin->Instance;
        id.PartyId = apOrigin->PartyId;
        id.RegistrantId = apOrigin->RegistrantId;
    }
    return id;
}

struct DormancyReservationGuard
{
    Dormancy::Store* Store = nullptr;
    Dormancy::Identity Id{};
    uint64_t Token = 0;

    void Commit() noexcept
    {
        if (Store && Token != 0)
        {
            Store->CommitReservation(Id, Token);
            Token = 0;
        }
    }

    ~DormancyReservationGuard() noexcept
    {
        if (Store && Token != 0)
        {
            Store->RollbackReservation(Id, Token);
            Token = 0;
        }
    }
};
}

CharacterService::CharacterService(World& aWorld, entt::dispatcher& aDispatcher) noexcept
    : m_world(aWorld)
    , m_updateConnection(aDispatcher.sink<UpdateEvent>().connect<&CharacterService::OnUpdate>(this))
    , m_interiorCellChangeEventConnection(aDispatcher.sink<CharacterInteriorCellChangeEvent>().connect<&CharacterService::OnCharacterInteriorCellChange>(this))
    , m_exteriorCellChangeEventConnection(aDispatcher.sink<CharacterExteriorCellChangeEvent>().connect<&CharacterService::OnCharacterExteriorCellChange>(this))
    , m_characterAssignRequestConnection(aDispatcher.sink<PacketEvent<AssignCharacterRequest>>().connect<&CharacterService::OnAssignCharacterRequest>(this))
    , m_transferOwnershipConnection(aDispatcher.sink<PacketEvent<RequestOwnershipTransfer>>().connect<&CharacterService::OnOwnershipTransferRequest>(this))
    , m_ownershipTransferEventConnection(aDispatcher.sink<OwnershipTransferEvent>().connect<&CharacterService::OnOwnershipTransferEvent>(this))
    , m_playerPartyChangedConnection(aDispatcher.sink<PlayerPartyChangedEvent>().connect<&CharacterService::OnPlayerPartyChanged>(this))
    , m_claimOwnershipConnection(aDispatcher.sink<PacketEvent<RequestOwnershipClaim>>().connect<&CharacterService::OnOwnershipClaimRequest>(this))
    , m_removeCharacterConnection(aDispatcher.sink<CharacterRemoveEvent>().connect<&CharacterService::OnCharacterRemoveEvent>(this))
    , m_characterSpawnedConnection(aDispatcher.sink<CharacterSpawnedEvent>().connect<&CharacterService::OnCharacterSpawned>(this))
    , m_referenceMovementSnapshotConnection(aDispatcher.sink<PacketEvent<ClientReferencesMoveRequest>>().connect<&CharacterService::OnReferencesMoveRequest>(this))
    , m_actionEventsConnection(aDispatcher.sink<PacketEvent<RequestActionEvents>>().connect<&CharacterService::OnActionEventsRequest>(this))
    , m_factionsChangesConnection(aDispatcher.sink<PacketEvent<RequestFactionsChanges>>().connect<&CharacterService::OnFactionsChanges>(this))
    , m_mountConnection(aDispatcher.sink<PacketEvent<MountRequest>>().connect<&CharacterService::OnMountRequest>(this))
    , m_newPackageConnection(aDispatcher.sink<PacketEvent<NewPackageRequest>>().connect<&CharacterService::OnNewPackageRequest>(this))
    , m_requestRespawnConnection(aDispatcher.sink<PacketEvent<RequestRespawn>>().connect<&CharacterService::OnRequestRespawn>(this))
    , m_syncExperienceConnection(aDispatcher.sink<PacketEvent<SyncExperienceRequest>>().connect<&CharacterService::OnSyncExperienceRequest>(this))
    , m_dialogueConnection(aDispatcher.sink<PacketEvent<DialogueRequest>>().connect<&CharacterService::OnDialogueRequest>(this))
    , m_subtitleConnection(aDispatcher.sink<PacketEvent<SubtitleRequest>>().connect<&CharacterService::OnSubtitleRequest>(this))
{
}

void CharacterService::Serialize(World& aRegistry, entt::entity aEntity, CharacterSpawnRequest* apSpawnRequest) noexcept
{
    const auto& characterComponent = aRegistry.get<CharacterComponent>(aEntity);

    apSpawnRequest->ServerId = World::ToInteger(aEntity);
    apSpawnRequest->AppearanceBuffer = characterComponent.SaveBuffer;
    apSpawnRequest->ChangeFlags = characterComponent.ChangeFlags;
    apSpawnRequest->FaceTints = characterComponent.FaceTints;
    apSpawnRequest->FactionsContent = characterComponent.FactionsContent;
    apSpawnRequest->IsDead = characterComponent.IsDead();
    apSpawnRequest->IsPlayer = characterComponent.IsPlayer();
    apSpawnRequest->IsWeaponDrawn = characterComponent.IsWeaponDrawn();
    apSpawnRequest->IsPlayerSummon = characterComponent.IsPlayerSummon();
    apSpawnRequest->PlayerId = characterComponent.PlayerId;

    const auto* pOwnerComponent = aRegistry.try_get<OwnerComponent>(aEntity);
    if (pOwnerComponent)
    {
        apSpawnRequest->OwnershipEpoch = pOwnerComponent->OwnershipEpoch;
    }

    const auto* pFormIdComponent = aRegistry.try_get<FormIdComponent>(aEntity);
    if (pFormIdComponent)
    {
        apSpawnRequest->FormId = pFormIdComponent->Id;
    }

    const auto* pInventoryComponent = aRegistry.try_get<InventoryComponent>(aEntity);
    if (pInventoryComponent)
    {
        apSpawnRequest->InventoryContent = pInventoryComponent->GetContent();
    }

    const auto* pActorValuesComponent = aRegistry.try_get<ActorValuesComponent>(aEntity);
    if (pActorValuesComponent)
    {
        apSpawnRequest->InitialActorValues = pActorValuesComponent->CurrentActorValues;
    }

    if (characterComponent.BaseId)
    {
        apSpawnRequest->BaseId = characterComponent.BaseId.Id;
    }

    if (characterComponent.LeveledNpcPickId)
    {
        apSpawnRequest->LeveledNpcPickId = characterComponent.LeveledNpcPickId.Id;
    }

    const auto* pMovementComponent = aRegistry.try_get<MovementComponent>(aEntity);
    if (pMovementComponent)
    {
        apSpawnRequest->Position = pMovementComponent->Position;
        apSpawnRequest->Rotation.x = pMovementComponent->Rotation.x;
        apSpawnRequest->Rotation.y = pMovementComponent->Rotation.z;
    }

    const auto* pCellIdComponent = aRegistry.try_get<CellIdComponent>(aEntity);
    if (pCellIdComponent)
    {
        apSpawnRequest->CellId = pCellIdComponent->Cell;
    }

    auto& animationComponent = aRegistry.get<AnimationComponent>(aEntity);
    apSpawnRequest->ActionsToReplay = animationComponent.ActionsReplayCache.FormRefinedReplayChain();
}

void CharacterService::SyncCorpseDormancyConfig() const noexcept
{
    const bool cEnabled = bEnableExperimentalCorpseDormancy;
    const uint64_t cClampedSec = std::clamp<uint64_t>(uCorpseDormancyLifetimeSec.value_as<uint64_t>(), 1ull, 86400ull);
    const uint64_t cLifetimeMs = cClampedSec * 1000ull;

    if (!cEnabled)
    {
        if (m_corpseDormancy.Enabled())
        {
            m_corpseDormancy.Configure(false);
            m_configuredDormancyLifetimeMs = 0;
        }
        return;
    }

    if (!m_corpseDormancy.Enabled() || m_configuredDormancyLifetimeMs != cLifetimeMs)
    {
        Dormancy::Limits limits{};
        limits.LifetimeMs = cLifetimeMs;
        m_corpseDormancy.Configure(true, limits);
        m_configuredDormancyLifetimeMs = cLifetimeMs;
    }
}

size_t CharacterService::PurgeDormantQuestCorpses(
    const GameId aQuestId, const uint32_t aPartyId, const uint32_t aRegistrantId) const noexcept
{
    if (!m_corpseDormancy.Enabled())
        return 0;

    const size_t cPurged = m_corpseDormancy.PurgeQuest(aQuestId, aPartyId, aRegistrantId);
    if (cPurged > 0)
    {
        spdlog::info(
            "Purged {} dormant quest corpse(s) for quest {:x}:{:x} (remaining={})",
            cPurged, aQuestId.ModId, aQuestId.BaseId, m_corpseDormancy.Count());
    }
    return cPurged;
}

void CharacterService::OnUpdate(const UpdateEvent&) const noexcept
{
    ProcessFactionsChanges();

    const uint64_t cNowMs = GameServer::Get()->GetTick();
    if (cNowMs >= m_nextDormancySweepMs)
    {
        m_nextDormancySweepMs = cNowMs + 1000ull;
        SyncCorpseDormancyConfig();
        if (m_corpseDormancy.Enabled() && m_corpseDormancy.Count() > 0)
            m_corpseDormancy.Expire(cNowMs);
    }
}

void CharacterService::OnCharacterExteriorCellChange(const CharacterExteriorCellChangeEvent& acEvent) const noexcept
{
    CharacterSpawnRequest spawnMessage;
    Serialize(m_world, acEvent.Entity, &spawnMessage);

    NotifyRemoveCharacter removeMessage;
    removeMessage.ServerId = World::ToInteger(acEvent.Entity);

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (acEvent.Owner == pPlayer || !m_world.IsInActorNarrativeScope(acEvent.Entity, *pPlayer))
            continue;

        if (pPlayer->GetCellComponent().WorldSpaceId != acEvent.WorldSpaceId || pPlayer->GetCellComponent().WorldSpaceId == acEvent.WorldSpaceId && !GridCellCoords::IsCellInGridCell(acEvent.CurrentCoords, pPlayer->GetCellComponent().CenterCoords, false))
        {
            pPlayer->Send(removeMessage);
        }
        else if (pPlayer->GetCellComponent().WorldSpaceId == acEvent.WorldSpaceId && GridCellCoords::IsCellInGridCell(acEvent.CurrentCoords, pPlayer->GetCellComponent().CenterCoords, false))
        {
            pPlayer->Send(spawnMessage);
        }
    }
}

void CharacterService::OnCharacterInteriorCellChange(const CharacterInteriorCellChangeEvent& acEvent) const noexcept
{
    CharacterSpawnRequest spawnMessage;
    Serialize(m_world, acEvent.Entity, &spawnMessage);

    NotifyRemoveCharacter removeMessage;
    removeMessage.ServerId = World::ToInteger(acEvent.Entity);

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (acEvent.Owner == pPlayer || !m_world.IsInActorNarrativeScope(acEvent.Entity, *pPlayer))
            continue;

        if (acEvent.NewCell == pPlayer->GetCellComponent().Cell)
            pPlayer->Send(spawnMessage);
        else
            pPlayer->Send(removeMessage);
    }
}

void CharacterService::OnAssignCharacterRequest(const PacketEvent<AssignCharacterRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;
    const auto& refId = message.ReferenceId;

    const auto isPlayer = (refId.ModId == 0 && refId.BaseId == 0x14);
    const auto isCustom = isPlayer || refId.ModId == std::numeric_limits<uint32_t>::max();

    // Check if id is the player
    if (!isCustom)
    {
        // Look for the character
        auto view = m_world.view<FormIdComponent, ActorValuesComponent, CharacterComponent, MovementComponent, CellIdComponent, OwnerComponent, InventoryComponent>();

        const auto itor = std::find_if(
            std::begin(view), std::end(view),
            [view, refId](auto entity)
            {
                const auto& formIdComponent = view.get<FormIdComponent>(entity);

                return formIdComponent.Id == refId;
            });

        if (itor != std::end(view))
        {
            spdlog::debug("FormId: {:x}:{:x} is already managed", refId.ModId, refId.BaseId);

            auto& ownerComponent = view.get<OwnerComponent>(*itor);
            auto& characterComponent = view.get<CharacterComponent>(*itor);
            const bool isOwner = ownerComponent.GetOwner() == acMessage.pPlayer;
            const bool transferToLeader = !isOwner && CanClaimOwnership(acMessage.pPlayer, *itor, ownerComponent.OwnershipEpoch, OwnershipTransferReason::LeaderAssignment);

            if (!characterComponent.LeveledNpcPickId && message.LeveledNpcPickId != GameId{})
            {
                characterComponent.LeveledNpcPickId = FormIdComponent(message.LeveledNpcPickId);
                spdlog::debug(
                    "Stored previously unknown leveled NPC pick {:x}:{:x} for FormId {:x}:{:x}",
                    message.LeveledNpcPickId.ModId,
                    message.LeveledNpcPickId.BaseId,
                    refId.ModId,
                    refId.BaseId);
            }

            AssignCharacterResponse response{};
            response.Cookie = message.Cookie;
            response.Owner = isOwner;
            PopulateAssignmentResponse(*itor, response);
            acMessage.pPlayer->Send(response);

            // The assignment response establishes a remote component before the grant arrives.
            if (transferToLeader)
                TransferOwnership(acMessage.pPlayer, *itor, OwnershipTransferReason::LeaderAssignment);

            return;
        }
    }

    // QER pilot: an actor created by a verified quest alias has a canonical identity (quest, alias, instance). Every
    // client that runs the alias fill creates its own local actor; they all map to the same server entity.
    if (refId.ModId == std::numeric_limits<uint32_t>::max() && message.QuestId != GameId{})
    {
        const auto* pAlias = QuestEntityRegistry::FindPilotAlias(message.QuestId, message.QuestAliasId);
        if (!pAlias)
        {
            spdlog::warn("Ignored unverified quest provenance {:x}:{:x} alias {} from player {:X}", message.QuestId.ModId, message.QuestId.BaseId, message.QuestAliasId, acMessage.pPlayer->GetId());
        }
        else
        {
            const uint32_t instance = m_world.GetQuestService().GetMq104Instance(*acMessage.pPlayer);
            const auto questView = m_world.view<QuestOriginComponent, CharacterComponent, OwnerComponent>();
            const auto canonical = std::find_if(
                std::begin(questView), std::end(questView),
                [&](const auto entity)
                {
                    const auto& origin = questView.get<QuestOriginComponent>(entity);
                    return !origin.Retired && origin.QuestId == message.QuestId && origin.AliasId == message.QuestAliasId &&
                           origin.Instance == instance && m_world.IsInActorNarrativeScope(entity, *acMessage.pPlayer);
                });

            if (canonical != std::end(questView))
            {
                const entt::entity cEntity = *canonical;
                auto& origin = questView.get<QuestOriginComponent>(cEntity);
                auto& character = questView.get<CharacterComponent>(cEntity);

                const auto& ownerComponent = questView.get<OwnerComponent>(cEntity);
                const auto* pCurrentOwner = ownerComponent.GetOwner();
                const bool sameOwner = pCurrentOwner == acMessage.pPlayer;
                auto& partyService = m_world.GetPartyService();
                const auto& partyId = acMessage.pPlayer->GetParty().JoinedPartyId;
                const bool narrativeAuthority = QuestService::IsProtagonistModeEnabled() && partyId && pCurrentOwner
                    && pCurrentOwner->GetParty().JoinedPartyId == partyId && partyService.IsPlayerLeader(acMessage.pPlayer);

                // What a registration may change is decided by QuestEntityRegistry::ClassifyRegistration (see its comments):
                // a state disagreement alone is not a respawn, and no registration resurrects a confirmed death or restores
                // inventory that was already looted.
                const bool sameRegistrant = origin.RegistrantId == acMessage.pPlayer->GetId();
                const auto outcome = QuestEntityRegistry::ClassifyRegistration(
                    {character.IsDead(), message.CurrentActorData.IsDead, sameRegistrant, sameRegistrant && origin.RegistrantLocalRef == refId.BaseId,
                     sameOwner, narrativeAuthority});

                if (outcome == QuestEntityRegistry::RegistrationOutcome::StaleLiveReport)
                    spdlog::debug("Quest alias {} ({}): entity {:X} is dead but the same reference {:X} reports alive; keeping the corpse, not a respawn", pAlias->Name, pAlias->AliasId, World::ToInteger(cEntity), refId.BaseId);
                else if (outcome == QuestEntityRegistry::RegistrationOutcome::KeepDeadCorpse)
                    spdlog::debug("Quest alias {} ({}): entity {:X} is dead and the registrant agrees; keeping its death state and inventory", pAlias->Name, pAlias->AliasId, World::ToInteger(cEntity));

                if (outcome == QuestEntityRegistry::RegistrationOutcome::NewGeneration)
                {
                    // The alias respawned a dead actor: a new creation generation of the same alias, not a replica.
                    const uint32_t nextGeneration = origin.Generation + 1;
                    spdlog::debug("Quest alias {} ({}) respawned: entity {:X} is dead, starting generation {}", pAlias->Name, pAlias->AliasId, World::ToInteger(cEntity), nextGeneration);
                    origin.Retired = true;
                    CreateCharacter(acMessage, nextGeneration);
                    return;
                }

                spdlog::debug(
                    "Quest alias {} ({}) instance {} generation {} maps to entity {:X}; registrant {:X} is {}",
                    pAlias->Name, pAlias->AliasId, instance, origin.Generation, World::ToInteger(cEntity), acMessage.pPlayer->GetId(),
                    sameOwner ? "the owner" : (narrativeAuthority ? "the narrative authority" : "a replica holder"));

                // Re-registration establishes a binding. Only the dedicated state messages may update an existing actor.
                if (outcome == QuestEntityRegistry::RegistrationOutcome::AuthoritativeBinding && !sameOwner)
                    TransferOwnership(acMessage.pPlayer, cEntity, OwnershipTransferReason::Reclaim);

                AssignCharacterResponse response{};
                response.Cookie = message.Cookie;
                response.Owner = ownerComponent.GetOwner() == acMessage.pPlayer;
                PopulateAssignmentResponse(cEntity, response);
                acMessage.pPlayer->Send(response);
                return;
            }
        }
    }

    // Script-created (temporary) actors have no stable FormId. The registering client re-registers the same
    // local reference (same local ref id, same NPC base) when its script or cell load recreates it. Creating a
    // second entity left the previous one alive as an orphaned replica on other clients (duplicated guards).
    // A registration with verified quest provenance is governed by the QER above: a new quest instance or generation must
    // never be folded into the previous run's entity by this creator-based rule.
    const bool hasVerifiedQuestOrigin = message.QuestId != GameId{} && QuestEntityRegistry::FindPilotAlias(message.QuestId, message.QuestAliasId);
    if (refId.ModId == std::numeric_limits<uint32_t>::max() && message.FormId != GameId{} && !hasVerifiedQuestOrigin)
    {
        const uint32_t creatorId = acMessage.pPlayer->GetId();
        const auto dynamicView = m_world.view<DynamicOriginComponent, CharacterComponent, OwnerComponent, CellIdComponent, MovementComponent, InventoryComponent, ActorValuesComponent>();
        const auto existing = std::find_if(
            std::begin(dynamicView), std::end(dynamicView),
            [&](const auto entity)
            {
                const auto& origin = dynamicView.get<DynamicOriginComponent>(entity);
                const auto& character = dynamicView.get<CharacterComponent>(entity);
                return origin.CreatorPlayerId == creatorId && origin.LocalRefId == refId.BaseId && character.BaseId.Id == message.FormId && !character.IsPlayer() && !character.IsPlayerSummon();
            });

        if (existing != std::end(dynamicView))
        {
            const entt::entity cEntity = *existing;
            const auto& cOrigin = dynamicView.get<DynamicOriginComponent>(cEntity);
            const bool cCanonicalDead = dynamicView.get<CharacterComponent>(cEntity).IsDead();
            const auto cOutcome = DynamicAdoption::Classify({cCanonicalDead, message.CurrentActorData.IsDead, cOrigin.ReleasedByCreator});

            if (cOutcome == DynamicAdoption::Outcome::KeepCanonical)
            {
                // The creator's report may be stale (AUD-NPC-01): keep the server's death, inventory, actor values and owner.
                const bool cRegistrantOwns = dynamicView.get<OwnerComponent>(cEntity).GetOwner() == acMessage.pPlayer;
                spdlog::info(
                    "Kept dynamic actor {:X} for player {:X} (local ref {:X}): server dead {}, reported dead {}, released by creator {}, "
                    "registrant owns it {}",
                    World::ToInteger(cEntity), creatorId, refId.BaseId, cCanonicalDead, message.CurrentActorData.IsDead,
                    cOrigin.ReleasedByCreator, cRegistrantOwns);

                // A non-owner response makes the client bind its reference as a replica and apply the server state. An owner
                // response would be treated as an echo of the client's own state (EVB-REV-NPC01-01 F1), so the owner is
                // answered as a replica too and then granted the actor again at a new epoch: the ownership notify, sent after
                // the response on the same reliable channel, reconciles its reference with the canonical state.
                AssignCharacterResponse response{};
                response.Cookie = message.Cookie;
                response.Owner = false;
                PopulateAssignmentResponse(cEntity, response);
                acMessage.pPlayer->Send(response);

                if (cRegistrantOwns)
                    TransferOwnership(acMessage.pPlayer, cEntity, OwnershipTransferReason::Reclaim, true, true);
                return;
            }

            spdlog::debug("Adopted dynamic actor {:X} for player {:X} (local ref {:X})", World::ToInteger(cEntity), creatorId, refId.BaseId);

            // The registering client holds the live reference, so its description replaces the stale one.
            auto& cell = dynamicView.get<CellIdComponent>(cEntity);
            cell = message.WorldSpaceId == GameId{}
                ? CellIdComponent(message.CellId)
                : CellIdComponent(message.CellId, message.WorldSpaceId, GridCellCoords::CalculateGridCellCoords(message.Position));

            auto& movement = dynamicView.get<MovementComponent>(cEntity);
            movement.Position = message.Position;
            movement.Rotation = {message.Rotation.x, 0.f, message.Rotation.y};
            movement.PositionCell = message.CellId;
            movement.PositionWorldSpace = message.WorldSpaceId;

            auto& character = dynamicView.get<CharacterComponent>(cEntity);
            character.SetDead(message.CurrentActorData.IsDead);
            character.SetWeaponDrawn(message.CurrentActorData.IsWeaponDrawn);
            if (message.LeveledNpcPickId != GameId{})
                character.LeveledNpcPickId = FormIdComponent(message.LeveledNpcPickId);

            dynamicView.get<InventoryComponent>(cEntity).Replace(message.CurrentActorData.InitialInventory);
            dynamicView.get<ActorValuesComponent>(cEntity).CurrentActorValues = message.CurrentActorData.InitialActorValues;

            // Hand the actor back to the client that holds the live reference; other clients receive the transfer.
            TransferOwnership(acMessage.pPlayer, cEntity, OwnershipTransferReason::Reclaim);

            AssignCharacterResponse response{};
            response.Cookie = message.Cookie;
            response.Owner = true;
            PopulateAssignmentResponse(cEntity, response);
            acMessage.pPlayer->Send(response);
            return;
        }
    }

    // This entity has no owner create it
    CreateCharacter(acMessage);
}

void CharacterService::OnOwnershipTransferRequest(const PacketEvent<RequestOwnershipTransfer>& acMessage) const noexcept
{
    const auto& message = acMessage.Packet;

    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent, MovementComponent>();
    const auto it = view.find(cEntity);
    if (it == view.end())
    {
        spdlog::debug("Ignored ownership release from player {:X} for missing actor {:X}", acMessage.pPlayer->GetId(), message.ServerId);
        return;
    }

    auto& ownerComponent = view.get<OwnerComponent>(*it);
    if (ownerComponent.GetOwner() != acMessage.pPlayer || ownerComponent.OwnershipEpoch != message.OwnershipEpoch)
    {
        const uint32_t ownerId = ownerComponent.GetOwner() ? ownerComponent.GetOwner()->GetId() : 0;
        spdlog::debug(
            "Ignored ownership release from player {:X} for actor {:X}; current owner is {:X} and requested epoch {} does not match {}",
            acMessage.pPlayer->GetId(), message.ServerId, ownerId, message.OwnershipEpoch, ownerComponent.OwnershipEpoch);
        return;
    }

    if (message.Reason != OwnershipReleaseReason::Relinquish && message.Reason != OwnershipReleaseReason::DeclineGrant)
    {
        spdlog::warn("Ignored ownership release with invalid reason from player {:X} for actor {:X}", acMessage.pPlayer->GetId(), message.ServerId);
        return;
    }

    auto& characterComponent = view.get<CharacterComponent>(*it);
    if (characterComponent.IsPlayerSummon())
    {
        spdlog::info("Removing summon {:X} after player {:X} relinquished ownership", message.ServerId, acMessage.pPlayer->GetId());
        m_world.GetDispatcher().trigger(CharacterRemoveEvent(message.ServerId));
        return;
    }

    if (message.Reason == OwnershipReleaseReason::Relinquish && (message.WorldSpaceId || message.CellId))
    {
        const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(cEntity);
        if (pFormIdComponent)
        {
            NotifyActorTeleport notify{};
            notify.FormId = pFormIdComponent->Id;
            notify.WorldSpaceId = message.WorldSpaceId;
            notify.CellId = message.CellId;
            notify.Position = message.Position;

            GameServer::Get()->SendToPlayers(notify, acMessage.pPlayer);
        }

        auto& cellIdComponent = view.get<CellIdComponent>(*it);
        cellIdComponent.WorldSpaceId = message.WorldSpaceId;
        cellIdComponent.Cell = message.CellId;
        cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(message.Position);

        auto& movementComponent = view.get<MovementComponent>(*it);
        movementComponent.Position = message.Position;
        movementComponent.PositionCell = message.CellId;
        movementComponent.PositionWorldSpace = message.WorldSpaceId;
    }

    // A normal release starts a fresh search. A declined grant continues the current
    // search, retaining failed candidates so unloaded clients cannot bounce ownership.
    if (message.Reason == OwnershipReleaseReason::Relinquish)
        ownerComponent.InvalidOwners.clear();

    ownerComponent.InvalidOwners.push_back(acMessage.pPlayer->GetId());

    TransferToNextOwner(cEntity, OwnershipTransferReason::Relinquish);
}

void CharacterService::OnOwnershipTransferEvent(const OwnershipTransferEvent& acEvent) const noexcept
{
    // A disconnect starts a fresh search; previously unavailable clients may be ready now.
    const auto view = m_world.view<OwnerComponent>();
    if (const auto it = view.find(acEvent.Entity); it != view.end())
        view.get<OwnerComponent>(*it).InvalidOwners.clear();

    TransferToNextOwner(acEvent.Entity, OwnershipTransferReason::OwnerUnavailable);
}

void CharacterService::OnPlayerPartyChanged(const PlayerPartyChangedEvent& acEvent) const noexcept
{
    Player* const pPlayer = acEvent.pPlayer;
    if (!pPlayer || acEvent.OldPartyId == acEvent.NewPartyId)
        return;

    const auto questView = m_world.view<QuestOriginComponent, OwnerComponent, CellIdComponent, CharacterComponent>();
    Vector<entt::entity> entities;
    entities.reserve(questView.size_hint());
    for (const auto entity : questView)
        entities.push_back(entity);

    for (const auto entity : entities)
    {
        if (!m_world.valid(entity))
            continue;

        const auto* pOrigin = m_world.try_get<QuestOriginComponent>(entity);
        const auto* pOwnerComponent = m_world.try_get<OwnerComponent>(entity);
        const auto* pCell = m_world.try_get<CellIdComponent>(entity);
        const auto* pCharacter = m_world.try_get<CharacterComponent>(entity);
        if (!pOrigin || !pOwnerComponent || !pCell || !pCharacter)
            continue;

        const bool cWasInScope = QuestEntityRegistry::SameNarrativeScope(
            pOrigin->PartyId, acEvent.OldPartyId, pOrigin->RegistrantId == pPlayer->GetId());
        const bool cIsInScope = m_world.IsInActorNarrativeScope(entity, *pPlayer);

        if (cWasInScope && !cIsInScope)
        {
            const uint32_t cServerId = World::ToInteger(entity);
            if (pOwnerComponent->GetOwner() == pPlayer)
            {
                m_world.get<OwnerComponent>(entity).InvalidOwners.clear();
                TransferToNextOwner(entity, OwnershipTransferReason::OwnerUnavailable);
            }

            if (!acEvent.IsDisconnecting)
            {
                NotifyRemoveCharacter removeMessage;
                removeMessage.ServerId = cServerId;
                pPlayer->Send(removeMessage);
            }
        }
        else if (!cWasInScope && cIsInScope && !acEvent.IsDisconnecting)
        {
            const auto& playerCell = pPlayer->GetCellComponent();
            if (pOwnerComponent->GetOwner() != pPlayer && playerCell && *pCell && playerCell.IsInRange(*pCell, pCharacter->IsDragon()))
            {
                CharacterSpawnRequest spawnMessage;
                Serialize(m_world, entity, &spawnMessage);
                pPlayer->Send(spawnMessage);
            }
        }
    }
}

void CharacterService::OnCharacterRemoveEvent(const CharacterRemoveEvent& acEvent) const noexcept
{
    const auto view = m_world.view<OwnerComponent>();
    const auto it = view.find(static_cast<entt::entity>(acEvent.ServerId));
    if (it == view.end())
        return;

    GameServer::Get()->GetWorld().GetScriptService().HandleCharacterDestoy(*it);

    NotifyRemoveCharacter response;
    response.ServerId = acEvent.ServerId;

    for (auto pPlayer : m_world.GetPlayerManager())
    {
        if (m_world.IsInActorNarrativeScope(*it, *pPlayer))
            pPlayer->Send(response);
    }

    m_world.destroy(*it);
    spdlog::debug("Character destroyed {:X}", acEvent.ServerId);
}

void CharacterService::OnOwnershipClaimRequest(const PacketEvent<RequestOwnershipClaim>& acMessage) const noexcept
{
    const auto& message = acMessage.Packet;
    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);

    if (!CanClaimOwnership(acMessage.pPlayer, cEntity, message.ExpectedOwnershipEpoch, OwnershipTransferReason::LeaderClaim))
        return;

    TransferOwnership(acMessage.pPlayer, cEntity, OwnershipTransferReason::LeaderClaim);
}

void CharacterService::OnCharacterSpawned(const CharacterSpawnedEvent& acEvent) const noexcept
{
    CharacterSpawnRequest message;
    Serialize(m_world, acEvent.Entity, &message);

    const auto& ownerComp = m_world.get<OwnerComponent>(acEvent.Entity);
    if (!GameServer::Get()->SendToPlayersInRange(message, acEvent.Entity, ownerComp.GetOwner()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);

    GameServer::Get()->GetWorld().GetScriptService().HandleCharacterSpawn(acEvent.Entity);
}

void CharacterService::OnReferencesMoveRequest(const PacketEvent<ClientReferencesMoveRequest>& acMessage) const noexcept
{
    OwnerView<MovementComponent, CellIdComponent, CharacterComponent> view(m_world, acMessage.GetSender());

    auto& message = acMessage.Packet;

    // The canonical position and cell must only advance on the current owner's capture timeline.
    // Packets can still be reordered between the relay and its recipients.
    Map<Player*, ServerReferencesMoveRequest> messages;
    const bool cRequireEpoch = (acMessage.pPlayer->GetCapabilities() & kCapMovementOwnershipEpoch) != 0;

    for (auto& [id, movement] : message.Updates)
    {
        const auto entity = static_cast<entt::entity>(id);

        auto itor = view.find(entity);
        if (itor == std::end(view))
        {
            spdlog::debug("{:x} requested move of {:x} but does not exist", acMessage.pPlayer->GetConnectionId(), World::ToInteger(entity));
            continue;
        }

        if (!m_world.IsInActorNarrativeScope(entity, *acMessage.pPlayer))
            continue;

        auto& movementComponent = view.get<MovementComponent>(*itor);
        const uint32_t cEpoch = view.get<OwnerComponent>(*itor).OwnershipEpoch;
        const auto epoch = message.OwnershipEpochs.find(id);
        if (epoch == message.OwnershipEpochs.end() ? cRequireEpoch : (epoch->second == 0 || epoch->second != cEpoch))
            continue;

        if (movementComponent.CaptureEpoch == cEpoch && message.Tick <= movementComponent.Tick)
            continue;

        auto& cellIdComponent = view.get<CellIdComponent>(*itor);
        const auto& characterComponent = view.get<CharacterComponent>(*itor);

        // The player's reliable cell entry owns interior, worldspace, and distant exterior transitions.
        // Exterior movement can cross nearby cells within the active grid between cell entry messages.
        if (characterComponent.IsPlayer() && cellIdComponent)
        {
            if (movement.WorldSpaceId != cellIdComponent.WorldSpaceId)
                continue;

            if (cellIdComponent.IsInInteriorCell())
            {
                if (movement.CellId != cellIdComponent.Cell)
                    continue;
            }
            else
            {
                const auto& playerCell = acMessage.pPlayer->GetCellComponent();
                const auto cReferenceCoords = (playerCell && playerCell.WorldSpaceId == cellIdComponent.WorldSpaceId)
                                                  ? playerCell.CenterCoords
                                                  : cellIdComponent.CenterCoords;
                if (cReferenceCoords != GridCellCoords{})
                {
                    const auto cMoveCoords = GridCellCoords::CalculateGridCellCoords(movement.Position.x, movement.Position.y);
                    if (!GridCellCoords::IsCellInGridCell(cMoveCoords, cReferenceCoords, false))
                        continue;
                }
            }
        }

        movementComponent.CaptureEpoch = cEpoch;
        movementComponent.Tick = message.Tick;
        movementComponent.Position = movement.Position;
        movementComponent.Rotation = glm::vec3(movement.Rotation.x, 0.f, movement.Rotation.y);
        movementComponent.Variables = movement.Variables;
        movementComponent.Direction = movement.Direction;
        movementComponent.PositionCell = movement.CellId;
        movementComponent.PositionWorldSpace = movement.WorldSpaceId;

        cellIdComponent.Cell = movement.CellId;
        cellIdComponent.WorldSpaceId = movement.WorldSpaceId;
        cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(movement.Position.x, movement.Position.y);

        if (m_world.GetPlayerManager().Count() <= 1)
            continue;

        for (auto pPlayer : m_world.GetPlayerManager())
        {
            if (pPlayer == acMessage.pPlayer || !cellIdComponent.IsInRange(pPlayer->GetCellComponent(), characterComponent.IsDragon()) ||
                !m_world.IsInActorNarrativeScope(entity, *pPlayer))
                continue;

            auto& relay = messages[pPlayer];
            relay.Tick = message.Tick;
            relay.Updates[id] = movement;
            if (pPlayer->GetCapabilities() & kCapMovementOwnershipEpoch)
                relay.OwnershipEpochs[id] = cEpoch;
        }
    }

    // Sent right away, Nagle would hold every relay back by up to 5 ms waiting for more to share the packet with
    for (auto& [pPlayer, relay] : messages)
        pPlayer->Send(relay, TiltedPhoques::kUnreliableNoNagle);
}

void CharacterService::OnActionEventsRequest(const PacketEvent<RequestActionEvents>& acMessage) const noexcept
{
    OwnerView<AnimationComponent> view(m_world, acMessage.GetSender());

    auto& message = acMessage.Packet;

    for (auto& [id, actions] : message.Actions)
    {
        const auto entity = static_cast<entt::entity>(id);

        auto itor = view.find(entity);
        if (itor == std::end(view))
        {
            // Distinguish an unknown entity from a stale sender: an in-flight request from the previous owner
            // arrives after the handoff (STAB-4, 21:01:25 actor 3706E) and its actions are dropped here.
            const auto* pCurrentOwner = m_world.valid(entity) ? m_world.try_get<OwnerComponent>(entity) : nullptr;
            if (pCurrentOwner)
            {
                spdlog::debug(
                    "{:x} sent {} action(s) for {:x} but is no longer its owner (current owner {:X}, epoch {}); actions dropped",
                    acMessage.pPlayer->GetConnectionId(), actions.size(), World::ToInteger(entity),
                    pCurrentOwner->GetOwner() ? pCurrentOwner->GetOwner()->GetId() : 0, pCurrentOwner->OwnershipEpoch);
            }
            else
                spdlog::debug("{:x} requested actions of {:x} but does not exist", acMessage.pPlayer->GetConnectionId(), World::ToInteger(entity));
            continue;
        }

        if (!m_world.IsInActorNarrativeScope(entity, *acMessage.pPlayer))
            continue;

        // Transient animation events of an earlier ownership epoch are dropped; persistent equipment, inventory and
        // weapon-drawn state travel in their own epoch-validated messages and are not affected.
        // A v3 peer MUST send an epoch for every actor; omission is rejected. A legacy peer is accepted on the owner check.
        const bool epochRequired = (acMessage.pPlayer->GetCapabilities() & kCapOwnershipEpochEvents) != 0;
        const auto epochIt = message.OwnershipEpochs.find(id);
        const bool hasEpoch = message.HasOwnershipEpochs && epochIt != message.OwnershipEpochs.end();
        if (epochRequired && !hasEpoch)
        {
            spdlog::warn("{:x} sent {} action(s) for {:x} without an ownership epoch (v3 peer); dropped", acMessage.pPlayer->GetConnectionId(), actions.size(), World::ToInteger(entity));
            continue;
        }
        if (hasEpoch)
        {
            const uint32_t currentEpoch = m_world.get<OwnerComponent>(entity).OwnershipEpoch;
            if (epochIt->second == 0 || epochIt->second != currentEpoch)
            {
                spdlog::debug("{:x} sent {} action(s) for {:x} at stale epoch {} (current {}); dropped", acMessage.pPlayer->GetConnectionId(), actions.size(), World::ToInteger(entity), epochIt->second, currentEpoch);
                continue;
            }
        }

        NotifyActionEvents notify;
        auto& acceptedActions = notify.Actions[id];

        for (auto& action : actions)
        {
            auto [canceled, reason] = GameServer::Get()->GetWorld().GetScriptService().HandleCharacterMove(entity);
            if (!canceled)
                acceptedActions.push_back(action);
        }

        if (acceptedActions.empty())
            continue;

        view.get<AnimationComponent>(*itor).ActionsReplayCache.AppendAll(acceptedActions);
        GameServer::Get()->SendToPlayersInRange(notify, entity, acMessage.pPlayer);
    }
}

void CharacterService::OnFactionsChanges(const PacketEvent<RequestFactionsChanges>& acMessage) const noexcept
{
    OwnerView<CharacterComponent> view(m_world, acMessage.GetSender());

    auto& message = acMessage.Packet;

    for (auto& [id, factions] : message.Changes)
    {
        auto it = view.find(static_cast<entt::entity>(id));

        if (it == std::end(view) || view.get<OwnerComponent>(*it).GetOwner() != acMessage.pPlayer ||
            !m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
            continue;

        auto& characterComponent = view.get<CharacterComponent>(*it);
        characterComponent.FactionsContent = factions;
        characterComponent.SetDirtyFactions(true);
    }
}

void CharacterService::OnMountRequest(const PacketEvent<MountRequest>& acMessage) const noexcept
{
    const auto& message = acMessage.Packet;
    const entt::entity cRiderEntity = static_cast<entt::entity>(message.RiderId);
    const entt::entity cMountEntity = static_cast<entt::entity>(message.MountId);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto riderIt = view.find(cRiderEntity);
    const auto mountIt = view.find(cMountEntity);

    if (riderIt == view.end() || mountIt == view.end() || cRiderEntity == cMountEntity)
    {
        spdlog::debug("Rejected mount request from player {:X} because rider {:X} or mount {:X} is invalid", acMessage.pPlayer->GetId(), message.RiderId, message.MountId);
        return;
    }

    if (!view.get<CharacterComponent>(*mountIt).IsMount())
    {
        spdlog::warn("Rejected mount request from player {:X} because actor {:X} is not a mount", acMessage.pPlayer->GetId(), message.MountId);
        return;
    }

    const auto& riderOwner = view.get<OwnerComponent>(*riderIt);
    const auto& mountOwner = view.get<OwnerComponent>(*mountIt);
    if (riderOwner.GetOwner() != acMessage.pPlayer || riderOwner.OwnershipEpoch != message.RiderOwnershipEpoch || mountOwner.OwnershipEpoch != message.MountOwnershipEpoch)
    {
        spdlog::debug(
            "Rejected stale mount request from player {:X} for rider {:X} at epoch {} and mount {:X} at epoch {}; current epochs are {} and {}",
            acMessage.pPlayer->GetId(), message.RiderId, message.RiderOwnershipEpoch, message.MountId, message.MountOwnershipEpoch,
            riderOwner.OwnershipEpoch, mountOwner.OwnershipEpoch);
        return;
    }

    const auto& mountCell = view.get<CellIdComponent>(*mountIt);
    if (!m_world.IsInActorNarrativeScope(*riderIt, *acMessage.pPlayer) || !m_world.IsInActorNarrativeScope(*mountIt, *acMessage.pPlayer) ||
        !acMessage.pPlayer->GetCellComponent().IsInRange(mountCell, view.get<CharacterComponent>(*mountIt).IsDragon()))
    {
        spdlog::debug("Rejected mount request from player {:X} because mount {:X} is out of range", acMessage.pPlayer->GetId(), message.MountId);
        return;
    }

    if (!TransferOwnership(acMessage.pPlayer, *mountIt, OwnershipTransferReason::Mount))
        return;

    NotifyMount notify;
    notify.RiderId = message.RiderId;
    notify.MountId = message.MountId;

    if (!GameServer::Get()->SendToPlayersInRange(notify, cMountEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::OnNewPackageRequest(const PacketEvent<NewPackageRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    NotifyNewPackage notify;
    notify.ActorId = message.ActorId;
    notify.PackageId = message.PackageId;

    const entt::entity cEntity = static_cast<entt::entity>(message.ActorId);
    const auto ownerView = m_world.view<OwnerComponent, CharacterComponent>();
    const auto it = ownerView.find(cEntity);
    if (it == ownerView.end() || ownerView.get<OwnerComponent>(*it).GetOwner() != acMessage.pPlayer ||
        !m_world.IsInActorNarrativeScope(cEntity, *acMessage.pPlayer))
        return;

    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::OnRequestRespawn(const PacketEvent<RequestRespawn>& acMessage) const noexcept
{
    auto view = m_world.view<OwnerComponent, CharacterComponent>();
    auto it = view.find(static_cast<entt::entity>(acMessage.Packet.ActorId));
    if (it == view.end())
    {
        spdlog::warn("No OwnerComponent found for actor id {:X}", acMessage.Packet.ActorId);
        return;
    }

    auto& ownerComponent = view.get<OwnerComponent>(*it);

    if (!m_world.IsInActorNarrativeScope(*it, *acMessage.pPlayer))
        return;

    // Replay cache needs to be cleared when a character respawns
    if (auto* pAnimationComponent = m_world.try_get<AnimationComponent>(*it))
        pAnimationComponent->ActionsReplayCache.Clear();

    if (ownerComponent.GetOwner() == acMessage.pPlayer)
    {
        if (!acMessage.Packet.AppearanceBuffer.empty())
        {
            auto& characterComponent = view.get<CharacterComponent>(*it);
            characterComponent.SaveBuffer = acMessage.Packet.AppearanceBuffer;
            characterComponent.ChangeFlags = acMessage.Packet.ChangeFlags;
        }

        NotifyRespawn notify;
        notify.ActorId = acMessage.Packet.ActorId;

        if (!GameServer::Get()->SendToPlayersInRange(notify, *it, acMessage.GetSender()))
            spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
    }
    else
    {
        CharacterSpawnRequest message;
        Serialize(m_world, *it, &message);

        acMessage.GetSender()->Send(message);
    }
}

void CharacterService::OnSyncExperienceRequest(const PacketEvent<SyncExperienceRequest>& acMessage) const noexcept
{
    if (!bEnableXpSync)
        return;

    NotifySyncExperience notify;
    notify.Experience = acMessage.Packet.Experience;

    const auto& partyComponent = acMessage.pPlayer->GetParty();
    GameServer::Get()->SendToParty(notify, partyComponent, acMessage.GetSender());
}

void CharacterService::OnDialogueRequest(const PacketEvent<DialogueRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    NotifyDialogue notify{};
    notify.ServerId = message.ServerId;
    notify.SoundFilename = message.SoundFilename;
    notify.SceneId = message.SceneId;
    notify.ScenePhase = message.ScenePhase;

    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);
    const auto ownerView = m_world.view<OwnerComponent, CharacterComponent>();
    const auto it = ownerView.find(cEntity);
    if (it == ownerView.end() || ownerView.get<OwnerComponent>(*it).GetOwner() != acMessage.pPlayer ||
        !m_world.IsInActorNarrativeScope(cEntity, *acMessage.pPlayer))
        return;

    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::OnSubtitleRequest(const PacketEvent<SubtitleRequest>& acMessage) const noexcept
{
    auto& message = acMessage.Packet;

    NotifySubtitle notify{};
    notify.ServerId = message.ServerId;
    notify.Text = message.Text;
    notify.SceneId = message.SceneId;
    notify.ScenePhase = message.ScenePhase;

    const entt::entity cEntity = static_cast<entt::entity>(message.ServerId);
    const auto ownerView = m_world.view<OwnerComponent, CharacterComponent>();
    const auto it = ownerView.find(cEntity);
    if (it == ownerView.end() || ownerView.get<OwnerComponent>(*it).GetOwner() != acMessage.pPlayer ||
        !m_world.IsInActorNarrativeScope(cEntity, *acMessage.pPlayer))
        return;

    if (!GameServer::Get()->SendToPlayersInRange(notify, cEntity, acMessage.GetSender()))
        spdlog::error("{}: SendToPlayersInRange failed", __FUNCTION__);
}

void CharacterService::CreateCharacter(const PacketEvent<AssignCharacterRequest>& acMessage, const uint32_t aQuestGeneration) const noexcept
{
    auto& message = acMessage.Packet;

    const auto gameId = message.ReferenceId;
    const auto baseId = message.FormId;

    const auto isTemporary = gameId.ModId == std::numeric_limits<uint32_t>::max();
    const auto isPlayer = (gameId.ModId == 0 && gameId.BaseId == 0x14);
    if (isPlayer && acMessage.pPlayer->GetCharacter().has_value())
    {
        spdlog::warn("Player {:X} sent duplicate player AssignCharacterRequest", acMessage.pPlayer->GetId());
        return;
    }

    const auto cEntity = m_world.create();
    const auto isCustom = isPlayer || isTemporary;

    // For player characters and temporary forms
    if (!isCustom)
    {
        m_world.emplace<FormIdComponent>(cEntity, gameId.BaseId, gameId.ModId);
    }
    else if (baseId != GameId{} && !isTemporary)
    {
        m_world.destroy(cEntity);
        spdlog::warn("Unexpected NpcId, player {:x} might be forging packets", acMessage.pPlayer->GetConnectionId());
        return;
    }

    auto* const pServer = GameServer::Get();

    m_world.emplace<OwnerComponent>(cEntity, acMessage.pPlayer);

    auto& cellIdComponent = m_world.emplace<CellIdComponent>(cEntity, message.CellId);
    if (message.WorldSpaceId != GameId{})
    {
        cellIdComponent.WorldSpaceId = message.WorldSpaceId;
        cellIdComponent.CenterCoords = GridCellCoords::CalculateGridCellCoords(message.Position);
    }

    auto& characterComponent = m_world.emplace<CharacterComponent>(cEntity);
    characterComponent.ChangeFlags = message.ChangeFlags;
    characterComponent.SaveBuffer = std::move(message.AppearanceBuffer);
    characterComponent.BaseId = FormIdComponent(message.FormId);
    if (isTemporary && !isPlayer)
    {
        m_world.emplace<DynamicOriginComponent>(cEntity, acMessage.pPlayer->GetId(), gameId.BaseId);

        if (message.QuestId != GameId{} && QuestEntityRegistry::FindPilotAlias(message.QuestId, message.QuestAliasId))
        {
            m_world.emplace<QuestOriginComponent>(cEntity, message.QuestId, message.QuestAliasId, m_world.GetQuestService().GetMq104Instance(*acMessage.pPlayer), aQuestGeneration, acMessage.pPlayer->GetId(), gameId.BaseId).PartyId =
                acMessage.pPlayer->GetParty().JoinedPartyId.value_or(QuestEntityRegistry::kNoParty);
            spdlog::debug("Entity {:X} is canonical for quest {:x}:{:x} alias {} (generation {})", World::ToInteger(cEntity), message.QuestId.ModId, message.QuestId.BaseId, message.QuestAliasId, aQuestGeneration);
        }
    }
    // Client-authoritative like BaseId; worst case a forged id changes which NPC identity renders.
    if (message.LeveledNpcPickId != GameId{})
        characterComponent.LeveledNpcPickId = FormIdComponent(message.LeveledNpcPickId);

    if (characterComponent.LeveledNpcPickId)
        spdlog::debug("Stored leveled NPC pick {:x}:{:x} for FormId {:x}:{:x}", message.LeveledNpcPickId.ModId, message.LeveledNpcPickId.BaseId, gameId.ModId, gameId.BaseId);
    characterComponent.FaceTints = message.FaceTints;
    characterComponent.FactionsContent = message.FactionsContent;

    bool restoredFromDormancy = false;
    Dormancy::Identity dormantId{};
    std::optional<Dormancy::Reservation> dormantReservation;
    DormancyReservationGuard dormantGuard{};
    SyncCorpseDormancyConfig();
    if (m_corpseDormancy.Enabled() && !isCustom)
    {
        const uint64_t cNowMs = pServer->GetTick();
        m_corpseDormancy.Expire(cNowMs);
        dormantId = MakeDormancyIdentity(gameId, m_world.try_get<QuestOriginComponent>(cEntity));
        dormantReservation = m_corpseDormancy.Reserve(dormantId, cNowMs);
        if (dormantReservation.has_value())
        {
            restoredFromDormancy = true;
            dormantGuard.Store = &m_corpseDormancy;
            dormantGuard.Id = dormantId;
            dormantGuard.Token = dormantReservation->Token;
        }
    }

    characterComponent.SetDead(restoredFromDormancy ? true : message.CurrentActorData.IsDead);
    characterComponent.SetPlayer(isPlayer);
    characterComponent.SetWeaponDrawn(restoredFromDormancy ? false : message.CurrentActorData.IsWeaponDrawn);
    characterComponent.SetDragon(message.IsDragon);
    characterComponent.SetMount(message.IsMount);
    characterComponent.SetPlayerSummon(message.IsPlayerSummon);

    auto& inventoryComponent = m_world.emplace<InventoryComponent>(cEntity);
    if (restoredFromDormancy)
    {
        inventoryComponent.RestoreFromDormancy(dormantReservation->Data.Loot, dormantReservation->Data.InventoryRevision);
        dormantGuard.Commit();
        spdlog::info(
            "Reactivated dormant persistent corpse {:x}:{:x} as entity {:X} (rev {}, entries {})",
            gameId.ModId, gameId.BaseId, World::ToInteger(cEntity),
            inventoryComponent.GetRevision(), inventoryComponent.GetContent().Entries.size());
    }
    else
    {
        inventoryComponent.Replace(message.CurrentActorData.InitialInventory);
    }

    auto& actorValuesComponent = m_world.emplace<ActorValuesComponent>(cEntity);
    actorValuesComponent.CurrentActorValues = message.CurrentActorData.InitialActorValues;

    spdlog::debug("FormId: {:x}:{:x} - NpcId: {:x}:{:x} assigned to {:x}", gameId.ModId, gameId.BaseId, baseId.ModId, baseId.BaseId, acMessage.pPlayer->GetConnectionId());

    auto& movementComponent = m_world.emplace<MovementComponent>(cEntity);
    movementComponent.Tick = pServer->GetTick();
    movementComponent.Position = message.Position;
    movementComponent.Rotation = {message.Rotation.x, 0.f, message.Rotation.y};
    movementComponent.PositionCell = message.CellId;
    movementComponent.PositionWorldSpace = message.WorldSpaceId;

    m_world.emplace<AnimationComponent>(cEntity);

    // If this is a player character store a ref and trigger an event
    if (isPlayer)
    {
        const auto pPlayer = acMessage.pPlayer;

        pPlayer->SetCharacter(cEntity);
        pPlayer->GetQuestLogComponent().QuestContent = message.QuestContent;
        characterComponent.PlayerId = pPlayer->GetId();

        auto& dispatcher = m_world.GetDispatcher();
        dispatcher.trigger(PlayerEnterWorldEvent(pPlayer));
    }

    AssignCharacterResponse response{};
    response.Cookie = message.Cookie;
    response.Owner = true;
    PopulateAssignmentResponse(cEntity, response);

    pServer->Send(acMessage.pPlayer->GetConnectionId(), response);

    auto& dispatcher = m_world.GetDispatcher();
    dispatcher.trigger(CharacterSpawnedEvent(cEntity));
}

void CharacterService::PopulateAssignmentResponse(const entt::entity aEntity, AssignCharacterResponse& aResponse) const noexcept
{
    aResponse.ServerId = World::ToInteger(aEntity);

    if (const auto* pOwnerComponent = m_world.try_get<OwnerComponent>(aEntity))
        aResponse.OwnershipEpoch = pOwnerComponent->OwnershipEpoch;

    if (const auto* pActorValuesComponent = m_world.try_get<ActorValuesComponent>(aEntity))
        aResponse.AllActorValues = pActorValuesComponent->CurrentActorValues;

    if (const auto* pInventoryComponent = m_world.try_get<InventoryComponent>(aEntity))
        aResponse.CurrentInventory = pInventoryComponent->GetContent();

    if (const auto* pCharacterComponent = m_world.try_get<CharacterComponent>(aEntity))
    {
        aResponse.PlayerId = pCharacterComponent->PlayerId;
        aResponse.IsDead = pCharacterComponent->IsDead();
        aResponse.IsWeaponDrawn = pCharacterComponent->IsWeaponDrawn();
        aResponse.LeveledNpcPickId = pCharacterComponent->LeveledNpcPickId.Id;

        if (pCharacterComponent->LeveledNpcPickId)
        {
            spdlog::debug(
                "Including leveled NPC pick in assignment response for actor {:X}, pick: {:x}:{:x}, owner: {}, epoch: {}",
                aResponse.ServerId,
                aResponse.LeveledNpcPickId.ModId,
                aResponse.LeveledNpcPickId.BaseId,
                aResponse.Owner,
                aResponse.OwnershipEpoch);
        }
    }

    if (const auto* pMovementComponent = m_world.try_get<MovementComponent>(aEntity))
        aResponse.Position = pMovementComponent->Position;

    if (const auto* pCellIdComponent = m_world.try_get<CellIdComponent>(aEntity))
    {
        aResponse.CellId = pCellIdComponent->Cell;
        aResponse.WorldSpaceId = pCellIdComponent->WorldSpaceId;
    }

    if (auto* pAnimationComponent = m_world.try_get<AnimationComponent>(aEntity))
        aResponse.ActionsToReplay = pAnimationComponent->ActionsReplayCache.FormRefinedReplayChain();
}

const char* CharacterService::GetOwnershipTransferReasonName(const OwnershipTransferReason aReason) noexcept
{
    switch (aReason)
    {
    case OwnershipTransferReason::LeaderAssignment:
        return "party leader assignment";
    case OwnershipTransferReason::LeaderClaim:
        return "party leader claim";
    case OwnershipTransferReason::Mount:
        return "mounting";
    case OwnershipTransferReason::Relinquish:
        return "owner relinquished control";
    case OwnershipTransferReason::OwnerUnavailable:
        return "owner became unavailable";
    case OwnershipTransferReason::Reclaim:
        return "dynamic actor reclaimed by its creator";
    }

    return "unknown reason";
}

bool CharacterService::CanClaimOwnership(Player* apPlayer, const entt::entity aEntity, const uint32_t aExpectedOwnershipEpoch, const OwnershipTransferReason aReason) const noexcept
{
    const uint32_t serverId = World::ToInteger(aEntity);
    const char* pReasonName = GetOwnershipTransferReasonName(aReason);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent, FormIdComponent>();
    const auto it = view.find(aEntity);
    if (it == view.end())
    {
        spdlog::debug("Rejected {} from player {:X} because actor {:X} is unavailable or temporary", pReasonName, apPlayer->GetId(), serverId);
        return false;
    }

    const auto& ownerComponent = view.get<OwnerComponent>(*it);
    const auto& characterComponent = view.get<CharacterComponent>(*it);
    const auto& cellIdComponent = view.get<CellIdComponent>(*it);
    Player* const pCurrentOwner = ownerComponent.GetOwner();
    const uint32_t currentOwnerId = pCurrentOwner ? pCurrentOwner->GetId() : 0;

    const auto reject = [&](const char* apReason)
    {
        spdlog::debug(
            "Rejected {} from player {:X} for actor {:X}: {} (requested epoch {}, current owner {:X}, current epoch {})",
            pReasonName, apPlayer->GetId(), serverId, apReason, aExpectedOwnershipEpoch, currentOwnerId, ownerComponent.OwnershipEpoch);
        return false;
    };

    if (aExpectedOwnershipEpoch == 0 || ownerComponent.OwnershipEpoch != aExpectedOwnershipEpoch)
        return reject("the ownership epoch is stale");

    if (!pCurrentOwner || pCurrentOwner == apPlayer)
        return reject("the player already owns the actor");

    if (characterComponent.IsMount() || characterComponent.IsPlayer())
        return reject("the actor cannot be claimed");

    if (!m_world.IsInActorNarrativeScope(aEntity, *apPlayer))
        return reject("the player is outside the actor's narrative scope");

    if (!apPlayer->GetCellComponent().IsInRange(cellIdComponent, characterComponent.IsDragon()))
        return reject("the actor is out of range");

    auto& partyService = m_world.GetPartyService();
    if (!partyService.IsPlayerInParty(apPlayer) || !partyService.IsPlayerLeader(apPlayer))
        return reject("the player is not the party leader");

    PartyService::Party* const pParty = partyService.GetPlayerParty(apPlayer);
    if (!pParty || std::find(pParty->Members.begin(), pParty->Members.end(), pCurrentOwner) == pParty->Members.end())
        return reject("the current owner is not in the party");

    return true;
}

bool CharacterService::TransferOwnership(
    Player* apPlayer, const entt::entity aEntity, const OwnershipTransferReason aReason, const bool aResetInvalidOwners, const bool aRenewSameOwner) const noexcept
{
    const char* pReasonName = GetOwnershipTransferReasonName(aReason);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto it = view.find(aEntity);
    if (!apPlayer || it == view.end())
    {
        spdlog::warn("Cannot transfer ownership of actor {:X} for {} because the target is invalid", World::ToInteger(aEntity), pReasonName);
        return false;
    }

    if (!m_world.IsInActorNarrativeScope(aEntity, *apPlayer))
    {
        spdlog::debug("Rejected ownership transfer of actor {:X} to player {:X} outside its narrative scope", World::ToInteger(aEntity), apPlayer->GetId());
        return false;
    }

    auto& ownerComponent = view.get<OwnerComponent>(*it);
    Player* const pOldOwner = ownerComponent.GetOwner();
    if (pOldOwner == apPlayer && !aRenewSameOwner)
        return true;

    const uint32_t oldOwnerId = pOldOwner ? pOldOwner->GetId() : 0;
    const uint32_t oldEpoch = ownerComponent.OwnershipEpoch;
    const uint32_t newEpoch = OwnershipEpoch::Next(oldEpoch);

    NotifyOwnershipTransfer notify{};
    notify.ServerId = World::ToInteger(aEntity);
    notify.OwnerPlayerId = apPlayer->GetId();
    notify.OwnershipEpoch = newEpoch;
    notify.CurrentActorData = BuildActorData(aEntity);
    notify.LeveledNpcPickId = view.get<CharacterComponent>(*it).LeveledNpcPickId.Id;

    ownerComponent.SetOwner(apPlayer);
    ownerComponent.OwnershipEpoch = newEpoch;

    // Once a script-created actor leaves its creator, the creator's registrations no longer describe it (AUD-NPC-01).
    if (auto* pOrigin = m_world.try_get<DynamicOriginComponent>(aEntity))
    {
        if (pOldOwner && pOldOwner != apPlayer && pOldOwner->GetId() == pOrigin->CreatorPlayerId)
            pOrigin->ReleasedByCreator = true;
    }
    if (aResetInvalidOwners)
        ownerComponent.InvalidOwners.clear();

    if (!GameServer::Get()->SendToPlayersInRange(notify, aEntity, pOldOwner))
        spdlog::error("Failed to broadcast ownership transfer for actor {:X}", notify.ServerId);

    // The former owner may already be out of range, so notify it directly as well while it remains in scope.
    if (pOldOwner && m_world.IsInActorNarrativeScope(aEntity, *pOldOwner))
        pOldOwner->Send(notify);

    spdlog::debug(
        "Transferred ownership of actor {:X} from player {:X} to player {:X} for {} (epoch {} to {}){}",
        notify.ServerId, oldOwnerId, notify.OwnerPlayerId, pReasonName, oldEpoch, newEpoch,
        notify.CurrentActorData.IsDead ? ", actor is dead" : "");

    return true;
}

void CharacterService::TransferToNextOwner(const entt::entity aEntity, const OwnershipTransferReason aReason) const noexcept
{
    const char* pReasonName = GetOwnershipTransferReasonName(aReason);
    const auto view = m_world.view<OwnerComponent, CharacterComponent, CellIdComponent>();
    const auto it = view.find(aEntity);
    if (it == view.end())
    {
        spdlog::warn("Cannot select a new owner for actor {:X} after {} because the actor is missing", World::ToInteger(aEntity), pReasonName);
        return;
    }

    auto& ownerComponent = view.get<OwnerComponent>(*it);
    const auto& characterComponent = view.get<CharacterComponent>(*it);
    const auto& cellIdComponent = view.get<CellIdComponent>(*it);

    for (Player* pPlayer : m_world.GetPlayerManager())
    {
        if (pPlayer == ownerComponent.GetOwner())
            continue;

        if (std::find(ownerComponent.InvalidOwners.begin(), ownerComponent.InvalidOwners.end(), pPlayer->GetId()) != ownerComponent.InvalidOwners.end())
            continue;

        if (!pPlayer->GetCellComponent().IsInRange(cellIdComponent, characterComponent.IsDragon()))
            continue;

        // Retain every owner that declined this handoff chain so the actor cannot bounce between unloaded clients.
        if (TransferOwnership(pPlayer, aEntity, aReason, false))
            return;
    }

    // A dead actor is a corpse that may still hold loot; make its destruction visible in the logs (round 0.2, dragon 200028).
    if (characterComponent.IsDead())
    {
        const auto* pInventoryComponent = m_world.try_get<InventoryComponent>(aEntity);
        const auto* pFormIdComponent = m_world.try_get<FormIdComponent>(aEntity);
        const auto* pQuestOrigin = m_world.try_get<QuestOriginComponent>(aEntity);
        SyncCorpseDormancyConfig();
        if (m_corpseDormancy.Enabled() && pFormIdComponent && !characterComponent.IsPlayer() &&
            !characterComponent.IsPlayerSummon() && !(pQuestOrigin && pQuestOrigin->Retired))
        {
            const uint64_t cNowMs = GameServer::Get()->GetTick();
            m_corpseDormancy.Expire(cNowMs);

            Dormancy::Record record{};
            record.Who = MakeDormancyIdentity(pFormIdComponent->Id, pQuestOrigin);
            record.LastServerId = World::ToInteger(aEntity);
            record.ConfirmedDead = true;
            record.Reason = aReason == OwnershipTransferReason::Relinquish ? Dormancy::ParkReason::CellUnloaded : Dormancy::ParkReason::OwnerDeparted;
            record.WorldSpace = cellIdComponent.WorldSpaceId;
            record.Cell = cellIdComponent.Cell;
            if (const auto* pMovement = m_world.try_get<MovementComponent>(aEntity))
            {
                record.X = pMovement->Position.x;
                record.Y = pMovement->Position.y;
                record.Z = pMovement->Position.z;
            }
            if (pInventoryComponent)
            {
                record.InventoryRevision = pInventoryComponent->GetRevision();
                record.Loot = pInventoryComponent->GetContent();
                record.HasQuestReference = record.Loot.ContainsQuestItems() || (pQuestOrigin != nullptr);
            }

            const auto parkResult = m_corpseDormancy.Park(std::move(record), cNowMs);
            spdlog::info(
                "Corpse dormancy park for {:x}:{:x} (entity {:X}, rev {}): result={} (stored={})",
                pFormIdComponent->Id.ModId, pFormIdComponent->Id.BaseId, World::ToInteger(aEntity),
                pInventoryComponent ? pInventoryComponent->GetRevision() : 0, static_cast<int>(parkResult), m_corpseDormancy.Count());
        }

        spdlog::warn(
            "Destroying dead actor {:X} after {} because no eligible owner remains, inventory entries: {}, owner epoch: {}",
            World::ToInteger(aEntity), pReasonName, pInventoryComponent ? pInventoryComponent->GetContent().Entries.size() : 0,
            ownerComponent.OwnershipEpoch);
    }
    else
        spdlog::debug("Removing actor {:X} after {} because no eligible owner remains", World::ToInteger(aEntity), pReasonName);
    m_world.GetDispatcher().trigger(CharacterRemoveEvent(World::ToInteger(aEntity)));
}

ActorData CharacterService::BuildActorData(const entt::entity acEntity) const noexcept
{
    ActorData actorData{};

    const auto* pActorValuesComponent = m_world.try_get<ActorValuesComponent>(acEntity);
    if (pActorValuesComponent)
    {
        actorData.InitialActorValues = pActorValuesComponent->CurrentActorValues;
    }

    const auto* pInventoryComponent = m_world.try_get<InventoryComponent>(acEntity);
    if (pInventoryComponent)
    {
        actorData.InitialInventory = pInventoryComponent->GetContent();
        spdlog::trace("Built actor inventory snapshot for {:X} at revision {}", World::ToInteger(acEntity), pInventoryComponent->GetRevision());
    }

    actorData.IsDead = false;
    const auto* pCharacterComponent = m_world.try_get<CharacterComponent>(acEntity);
    if (pCharacterComponent)
    {
        actorData.IsDead = pCharacterComponent->IsDead();
        actorData.IsWeaponDrawn = pCharacterComponent->IsWeaponDrawn();
    }

    return actorData;
}

void CharacterService::ProcessFactionsChanges() const noexcept
{
    static std::chrono::steady_clock::time_point lastSendTimePoint;
    constexpr auto cDelayBetweenSnapshots = 2000ms;

    const auto now = std::chrono::steady_clock::now();
    if (now - lastSendTimePoint < cDelayBetweenSnapshots)
        return;

    lastSendTimePoint = now;

    const auto characterView = m_world.view<CellIdComponent, CharacterComponent, OwnerComponent>();
    TiltedPhoques::Vector<entt::entity> dirtyActors;
    for (const entt::entity entity : characterView)
    {
        if (characterView.get<CharacterComponent>(entity).IsDirtyFactions())
            dirtyActors.push_back(entity);
    }

    if (dirtyActors.empty())
        return;

    TiltedPhoques::Set<uint32_t> refusedActors;
    for (auto* pPlayer : m_world.GetPlayerManager())
    {
        NotifyFactionsChanges message;
        const auto flush = [&]() noexcept
        {
            if (message.Changes.empty())
                return;

            if (!pPlayer->Send(message))
            {
                for (const auto& [id, factions] : message.Changes)
                    refusedActors.insert(id);
            }
            message.Changes.clear();
        };

        for (const entt::entity entity : dirtyActors)
        {
            const auto& [cell, character, owner] = characterView.get<CellIdComponent, CharacterComponent, OwnerComponent>(entity);
            if (pPlayer == owner.GetOwner() || !cell.IsInRange(pPlayer->GetCellComponent(), character.IsDragon()) ||
                !m_world.IsInActorNarrativeScope(entity, *pPlayer))
                continue;

            message.Changes[World::ToInteger(entity)] = character.FactionsContent;
            if (message.Changes.size() == Factions::kSnapshotsPerPacket)
                flush();
        }

        flush();
    }

    // Reliable admission is per observer. A refused batch leaves its latest absolute snapshots
    // dirty so they can be retried on the next update. An observer can safely apply a snapshot twice.
    for (const entt::entity entity : dirtyActors)
    {
        if (refusedActors.find(World::ToInteger(entity)) == refusedActors.end())
            characterView.get<CharacterComponent>(entity).SetDirtyFactions(false);
    }
}
