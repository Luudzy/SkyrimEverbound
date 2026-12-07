#include <TiltedOnlinePCH.h>

#include <Systems/InterpolationSystem.h>
#include <Components.h>
#include <EngineBridge/ActorBindingTracker.h>

#include <AI/AIProcess.h>
#include <Misc/MiddleProcess.h>

#include <Games/References.h>
#include <Forms/TESObjectCELL.h>
#include <ActorNativeGuard.h>
#include <World.h>

namespace
{
// Past the newest snapshot the actor keeps moving for at most this long, then holds still until data arrives
constexpr double cMaxExtrapolation = 150.0;
// Consecutive snapshots further apart than this are a teleport, not movement to interpolate across
constexpr float cTeleportDistance = 1024.f;
// Larger corrections snap instead of sliding the actor into place
constexpr float cMaxPositionCorrection = 256.f;
// Time constant of the correction fading out, ~95% of it is gone after three times this
constexpr double cPositionCorrectionTime = 50.0;
constexpr size_t cMaxTimePoints = 64;
} // namespace

void InterpolationSystem::Update(
    World& aWorld, const entt::entity aEntity, Actor* apActor, InterpolationComponent& aInterpolationComponent, const double aNow) noexcept
{
    auto& clock = aInterpolationComponent.Clock;
    const double cDeltaTime = clock.Advance(aNow);

    auto& movements = aInterpolationComponent.TimePoints;

    if (movements.empty())
        return;

    const bool cDeadWithSinglePoint = movements.size() < 2 && apActor && apActor->IsDead();
    if (movements.size() < 2 && !cDeadWithSinglePoint)
        return;

    // Raw authoritative owner snapshot position (never extrapolated) used for dead corpse convergence.
    const glm::vec3 cRawAuthoritativePosition = movements.back().Position;

    const double cRenderTick = clock.GetRenderTick();

    while (movements.size() > 2)
    {
        const auto& second = *(++movements.begin());
        if (cRenderTick >= static_cast<double>(second.Tick))
            movements.pop_front();
        else
            break;
    }

    const auto& first = *(movements.begin());
    const auto& second = movements.size() >= 2 ? *(++movements.begin()) : first;

    const auto tickDelta = static_cast<double>(second.Tick - first.Tick);
    const float cActorTeleportDist = apActor
        ? ActorNativeGuard::TeleportDistanceForActor(apActor->IsDragon(), apActor->actorState.GetFlyState())
        : cTeleportDistance;
    const bool cIsTeleport = glm::distance(first.Position, second.Position) > cActorTeleportDist;

    glm::vec3 position{};
    auto delta = 1.f;
    bool isExtrapolating = false;

    if (cRenderTick <= static_cast<double>(second.Tick))
    {
        if (tickDelta > 0.0)
            delta = static_cast<float>(std::clamp((cRenderTick - static_cast<double>(first.Tick)) / tickDelta, 0.0, 1.0));

        // Stay at the old position until the teleport happens
        if (cIsTeleport && delta < 1.f)
            delta = 0.f;

        position = TiltedPhoques::Lerp(first.Position, second.Position, delta);
    }
    else
    {
        // The next snapshot is late, keep going the way the actor was moving rather than freezing it
        position = second.Position;

        if (!cIsTeleport && tickDelta > 0.0)
        {
            const double cExtrapolationTime = std::min(cRenderTick - static_cast<double>(second.Tick), cMaxExtrapolation);
            position = TiltedPhoques::Lerp(first.Position, second.Position, static_cast<float>(1.0 + cExtrapolationTime / tickDelta));
            isExtrapolating = true;
        }
    }

    auto& positionError = aInterpolationComponent.PositionError;

    // The late snapshot arrived, so the actor is no longer where extrapolation put it
    if (aInterpolationComponent.HasNewTimePoint && aInterpolationComponent.IsExtrapolating)
        positionError = aInterpolationComponent.Position - position;

    if (cIsTeleport || glm::length(positionError) > cMaxPositionCorrection)
        positionError = {};
    else
        positionError *= static_cast<float>(std::exp(-cDeltaTime / cPositionCorrectionTime));

    aInterpolationComponent.HasNewTimePoint = false;
    aInterpolationComponent.IsExtrapolating = isExtrapolating;
    aInterpolationComponent.Position = position + positionError;

    // Don't try to move a null actor
    if (!apActor)
        return;

    const auto* pRemote = aWorld.try_get<RemoteComponent>(aEntity);
    const auto* pForm = aWorld.try_get<FormIdComponent>(aEntity);
    if (!pRemote || !pForm || aWorld.all_of<LocalComponent>(aEntity) || !apActor->GetExtension()->IsRemote())
        return;

    const uint32_t cFormId = apActor->formID;
    const uint64_t cNativeInstanceId = pForm->NativeInstanceId;
    if (pForm->Id != cFormId ||
        (cNativeInstanceId != 0 && !ActorNativeGuard::IsSameNativeInstance(apActor->GetExtension()->GetInstanceId(), cNativeInstanceId)))
        return;

    const uint32_t cServerId = pRemote->Id;
    const uint32_t cEpoch = pRemote->OwnershipEpoch;
    auto& bindings = aWorld.GetActorBindings();
    const uint32_t cGeneration = bindings.GetGeneration(cServerId);
    const uint32_t cSession = bindings.GetSession();
    if (cEpoch == 0 || cGeneration == 0)
        return;

    GamePtr<Actor> actorRef(apActor);
    const auto cResolveReplica = [&]() noexcept -> Actor* {
        if (!aWorld.valid(aEntity) || bindings.GetSession() != cSession ||
            !bindings.IsBindingCurrent(cServerId, cEpoch, cGeneration) || aWorld.all_of<LocalComponent>(aEntity))
            return nullptr;

        const auto* pCurrentForm = aWorld.try_get<FormIdComponent>(aEntity);
        const auto* pCurrentRemote = aWorld.try_get<RemoteComponent>(aEntity);
        if (!pCurrentForm || pCurrentForm->Id != cFormId || pCurrentForm->NativeInstanceId != cNativeInstanceId ||
            !pCurrentRemote || pCurrentRemote->Id != cServerId || pCurrentRemote->OwnershipEpoch != cEpoch)
            return nullptr;

        Actor* pCurrent = Cast<Actor>(TESForm::GetById(cFormId));
        if (pCurrent != *actorRef || !pCurrent->GetExtension()->IsRemote())
            return nullptr;
        if (cNativeInstanceId != 0 && !ActorNativeGuard::IsSameNativeInstance(pCurrent->GetExtension()->GetInstanceId(), cNativeInstanceId))
            return nullptr;
        return pCurrent;
    };

    const glm::vec3 cTargetPosition = aInterpolationComponent.Position;
    const glm::vec3 cPosDelta = cTargetPosition - apActor->position;
    const float cPosDistSq = cPosDelta.x * cPosDelta.x + cPosDelta.y * cPosDelta.y + cPosDelta.z * cPosDelta.z;
    const bool cIsDead = apActor->IsDead();
    const uint32_t cKnockState = apActor->actorState.GetKnockState();

    // STAB-026: Dead remote actors never receive 60Hz ForcePosition / LoadAnimationVariables / SetRotation
    // (which fights Havok ragdoll or splits TESObjectREFR::position from the skeleton). Instead, once the
    // owner's raw authoritative corpse position has settled at rest and this replica's corpse is > 24u away,
    // translate its dynamic Havok rigid bodies and reference together with zeroed velocities.
    if (cIsDead)
    {
        const glm::vec3 cCorpseDelta = cRawAuthoritativePosition - apActor->position;
        const float cCorpseDistSq =
            cCorpseDelta.x * cCorpseDelta.x + cCorpseDelta.y * cCorpseDelta.y + cCorpseDelta.z * cCorpseDelta.z;
        const bool cCanConverge =
            apActor->GetNiNode() != nullptr &&
            ActorNativeGuard::CanMoveActorToCell(
                cFormId == 0x14, apActor->parentCell != nullptr,
                apActor->parentCell && apActor->parentCell->loadedCellData != nullptr);
        if (cCanConverge)
        {
            const bool cHadPrevTarget = aInterpolationComponent.HasCorpseTarget;
            const glm::vec3 cTargetStep =
                cHadPrevTarget ? (cRawAuthoritativePosition - aInterpolationComponent.LastCorpseTarget) : glm::vec3{};
            const float cTargetStepDistSq =
                cTargetStep.x * cTargetStep.x + cTargetStep.y * cTargetStep.y + cTargetStep.z * cTargetStep.z;
            // EVB-REV-V1-STAB026-01 F3: hold LastCorpseTarget as a settle anchor and only advance it
            // when first seeded or when cumulative drift exceeds kCorpseTargetStillRadiusSq (4u), so a
            // slow slope slide across multiple frames resets settling instead of firing prematurely.
            if (!cHadPrevTarget || cTargetStepDistSq > ActorNativeGuard::kCorpseTargetStillRadiusSq)
            {
                aInterpolationComponent.LastCorpseTarget = cRawAuthoritativePosition;
                aInterpolationComponent.HasCorpseTarget = true;
            }

            if (ActorNativeGuard::ShouldConvergeSettledCorpse(
                    true, cCorpseDistSq, cTargetStepDistSq, cHadPrevTarget, cDeltaTime,
                    aInterpolationComponent.CorpseStableMs, aInterpolationComponent.CorpseConvergeCooldownMs,
                    aInterpolationComponent.CorpseConvergeAttempts))
            {
                spdlog::info(
                    "Converging settled remote corpse {:X} (server {:X}, session {}, epoch {}, gen {}, attempt {}, dist {:.1f}) "
                    "from ({:.1f}, {:.1f}, {:.1f}) to raw owner ({:.1f}, {:.1f}, {:.1f})",
                    cFormId, cServerId, cSession, cEpoch, cGeneration,
                    static_cast<uint32_t>(aInterpolationComponent.CorpseConvergeAttempts),
                    std::sqrt(cCorpseDistSq), apActor->position.x, apActor->position.y, apActor->position.z,
                    cRawAuthoritativePosition.x, cRawAuthoritativePosition.y, cRawAuthoritativePosition.z);
                apActor->ConvergeDeadRagdollToPosition(cRawAuthoritativePosition);
            }
        }
        else
        {
            // EVB-REV-V1-STAB026-01 F3: clear settle/attempt state whenever 3D or cell unloads within
            // relevance so reloading 3D starts fresh instead of firing immediately or staying locked out.
            aInterpolationComponent.HasCorpseTarget = false;
            aInterpolationComponent.CorpseStableMs = 0.0;
            aInterpolationComponent.CorpseConvergeCooldownMs = 0.0;
            aInterpolationComponent.CorpseConvergeAttempts = 0;
        }
        return;
    }

    aInterpolationComponent.HasCorpseTarget = false;
    aInterpolationComponent.CorpseStableMs = 0.0;
    aInterpolationComponent.CorpseConvergeCooldownMs = 0.0;
    aInterpolationComponent.CorpseConvergeAttempts = 0;

    // If a LIVE remote actor (e.g. a player knocked down by a dungeon trap) remains stuck in Havok knockdown
    // after the owner has stood up and moved away, recover via MoveTo (ID 56626 -> ForceState ID 37313)
    // with a cooldown instead of dragging a half-ragdolled skeleton underground with ForcePosition.
    if (ActorNativeGuard::ShouldRecoverStuckKnockdownRagdoll(
            cIsDead, cKnockState, cIsTeleport, cPosDistSq, cDeltaTime,
            aInterpolationComponent.RagdollDriftMs, aInterpolationComponent.RagdollRecoveryCooldownMs))
    {
        if (ActorNativeGuard::CanMoveActorToCell(cFormId == 0x14, apActor->parentCell != nullptr, apActor->parentCell && apActor->parentCell->loadedCellData != nullptr))
        {
            spdlog::info("Recovering stuck knockdown ragdoll for remote actor {:X} (knockState {}, distSq {:.0f})", cFormId, cKnockState, cPosDistSq);
            apActor->MoveTo(apActor->parentCell, cTargetPosition);
            if (Actor* pPostActor = cResolveReplica(); pPostActor && !pPostActor->IsDead())
                pPostActor->actorState.flags1 &= ~0x0E000000u;
            return;
        }
    }

    const bool cSuppressCorpseOrRagdoll = ActorNativeGuard::ShouldSuppressCorpseOrRagdollPose(
        cIsDead, cKnockState, cIsTeleport, cPosDistSq);
    if (cSuppressCorpseOrRagdoll)
        return;

    const uint32_t cSitSleepState = apActor->actorState.GetSitSleepState();
    const bool cHasOccupiedFurniture = apActor->currentProcess && apActor->currentProcess->middleProcess &&
        apActor->currentProcess->middleProcess->occupiedFurniture.handle.iBits != 0;
    const bool cUpdatePosition = !ActorNativeGuard::ShouldSuppressFurnitureDriftPositionWithRecovery(
        cSitSleepState, cIsTeleport, cPosDistSq, cDeltaTime,
        aInterpolationComponent.FurnitureDriftMs);
    if (cUpdatePosition && ActorNativeGuard::ShouldAttemptStaleFurnitureExit(
            cSitSleepState, cHasOccupiedFurniture, cDeltaTime,
            aInterpolationComponent.FurnitureExitCooldownMs, aInterpolationComponent.FurnitureExitAttempts))
    {
        // When a remote actor leaves its furniture/ambush marker (e.g. a waking sarcophagus Draugr),
        // call Actor::ExitFurniture (ID 38697) with a cooldown + attempt cap before ForcePosition so
        // the behavior graph drops its seated/crossed-arms sleep pose without risking a 60Hz loop.
        apActor->ExitFurniture(true);
        // Capture a fresh actor and seat state on the next tick.
        return;
    }

    // Copy snapshot values by value BEFORE any potentially reentrant native call (ForcePosition / LoadAnimationVariables)
    // so ECS or TimePoints mutations cannot leave dangling references.
    const AnimationVariables cVariables = second.Variables;
    const float cDirection = second.Direction;
    const auto rotA = first.Rotation;
    const auto rotB = second.Rotation;

    const auto deltaX = TiltedPhoques::DeltaAngle(rotA.x, rotB.x, true) * delta;
    const auto deltaY = TiltedPhoques::DeltaAngle(rotA.y, rotB.y, true) * delta;
    const auto deltaZ = TiltedPhoques::DeltaAngle(rotA.z, rotB.z, true) * delta;

    auto finalX = TiltedPhoques::Mod(rotA.x + deltaX, float(TiltedPhoques::Pi * 2));
    if (finalX > 0.f && finalX > float(TiltedPhoques::Pi / 2))
        finalX -= TiltedPhoques::Pi * 2;

    const auto finalY = TiltedPhoques::Mod(rotA.y + deltaY, float(TiltedPhoques::Pi * 2));
    const auto finalZ = TiltedPhoques::Mod(rotA.z + deltaZ, float(TiltedPhoques::Pi * 2));

    if (cUpdatePosition)
    {
        apActor->ForcePosition(cTargetPosition);
        apActor = cResolveReplica();
        if (!apActor)
            return;
    }

    apActor->LoadAnimationVariables(cVariables);
    apActor = cResolveReplica();
    if (!apActor)
        return;

    if (apActor->currentProcess && apActor->currentProcess->middleProcess)
    {
        apActor->currentProcess->middleProcess->direction = cDirection;
    }

    apActor->SetRotation(finalX, finalY, finalZ);
}

void InterpolationSystem::AddPoint(InterpolationComponent& aInterpolationComponent, InterpolationComponent::TimePoint aPoint, const double aArrivalTime) noexcept
{
    if (!aInterpolationComponent.Clock.AddSample(aArrivalTime, aPoint.Tick))
        return;

    auto& timePoints = aInterpolationComponent.TimePoints;

    // Snapshots are unreliable and can arrive out of order
    auto itor = std::begin(timePoints);
    while (itor != std::end(timePoints) && itor->Tick < aPoint.Tick)
        ++itor;

    timePoints.insert(itor, std::move(aPoint));
    aInterpolationComponent.HasNewTimePoint = true;

    while (timePoints.size() > cMaxTimePoints)
        timePoints.pop_front();
}

uint64_t InterpolationSystem::GetPlaybackTick(const InterpolationComponent& acInterpolationComponent) noexcept
{
    // The render tick stays at 0 until the first snapshot arrives
    return static_cast<uint64_t>(std::max(acInterpolationComponent.Clock.GetRenderTick(), 0.0));
}

InterpolationComponent& InterpolationSystem::Setup(World& aWorld, const entt::entity aEntity) noexcept
{
    return aWorld.emplace_or_replace<InterpolationComponent>(aEntity);
}

void InterpolationSystem::Clean(World& aWorld, const entt::entity aEntity) noexcept
{
    if (aWorld.all_of<InterpolationComponent>(aEntity))
        aWorld.remove<InterpolationComponent>(aEntity);
}
