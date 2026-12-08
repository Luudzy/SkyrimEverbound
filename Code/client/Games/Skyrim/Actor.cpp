#include <Games/References.h>
#include <NetImmerse/NiNode.h>
#include <Games/Skyrim/EquipManager.h>
#include <AI/AIProcess.h>
#include <Misc/MiddleProcess.h>
#include <Misc/GameVM.h>
#include <DefaultObjectManager.h>
#include <Forms/TESNPC.h>
#include <Forms/TESFaction.h>
#include <Forms/TESQuest.h>
#include <Components/TESActorBaseData.h>
#include <ExtraData/ExtraFactionChanges.h>
#include <ExtraData/ExtraLeveledCreature.h>
#include <Games/Memory.h>
#include <Combat/CombatController.h>

#include <Events/HealthChangeEvent.h>
#include <ActorNativeGuard.h>
#include <Services/InventoryMutation.h>
#include <Events/MountEvent.h>
#include <Events/DialogueEvent.h>
#include <Games/Misc/MenuTopicManager.h>
#include <Events/HitEvent.h>
#include <Events/RemoveSpellEvent.h>

#include <Games/TES.h>
#include <World.h>
#include <Services/PapyrusService.h>

#include <Forms/ActorValueInfo.h>
#include <Forms/TESRace.h>

#include <Effects/ValueModifierEffect.h>

#include <Games/Skyrim/Misc/InventoryEntry.h>
#include <Games/Skyrim/ExtraData/ExtraCount.h>
#include <Games/Misc/ActorKnowledge.h>

#include <ExtraData/ExtraDataList.h>
#include <ExtraData/ExtraCharge.h>
#include <ExtraData/ExtraCount.h>
#include <ExtraData/ExtraEnchantment.h>
#include <ExtraData/ExtraHealth.h>
#include <ExtraData/ExtraPoison.h>
#include <ExtraData/ExtraSoul.h>
#include <ExtraData/ExtraTextDisplayData.h>
#include <Forms/EnchantmentItem.h>
#include <Forms/AlchemyItem.h>
#include <Forms/SpellItem.h>
#include <Forms/TESShout.h>
#include <Forms/TESObjectCELL.h>

#include <Structs/Skyrim/AnimationGraphDescriptor_BHR_Master.h>

#include <Games/Overrides.h>
#include <Games/Skyrim/BSAnimationGraphManager.h>
#include <Havok/hkbStateMachine.h>
#include <Havok/hkbBehaviorGraph.h>
#include <Havok/bhkCharacterController.h>

#include <ModCompat/BehaviorVar.h>

namespace
{
void QueueActorInventoryChange(InventoryMutation::Tracker::Capture& aCapture, Actor* apActor, InventoryChangeEvent aEvent, TESObjectREFR* apTransferReference = nullptr)
{
    auto& runner = World::Get().GetRunner();
    const uint64_t cSession = runner.CaptureSession();
    auto ownershipToken = Utils::GetLocalOwnershipToken(apActor->formID);
    if (!ownershipToken && apTransferReference == PlayerCharacter::Get())
        ownershipToken = Utils::GetRemoteOwnershipToken(apActor->formID);

    if (!ownershipToken)
    {
        // Not captured, but the native edit must still not overlap an inventory replacement of this actor.
        InventoryMutation::g_tracker.AwaitFence(aCapture, apActor->formID);
        return;
    }

    aEvent.ServerId = ownershipToken->ServerId;
    aEvent.OwnershipEpoch = ownershipToken->OwnershipEpoch;
    InventoryMutation::Queue(aCapture, runner, cSession, std::move(aEvent));
}
}

#ifdef SAVE_STUFF

#include <Games/Skyrim/SaveLoad.h>
#include "Actor.h"

void Actor::Save_Reversed(const uint32_t aChangeFlags, Buffer::Writer& aWriter)
{
    BGSSaveFormBuffer buffer;

    Save(&buffer);

    AIProcess* pProcess = currentProcess;
    const int32_t handlerId = pProcess != nullptr ? pProcess->handlerId : -1;

    aWriter.WriteBytes((uint8_t*)&handlerId, 4); // TODO: is this needed ?
    aWriter.WriteBytes((uint8_t*)&flags1, 4);

    //     if (!handlerId
    //         && (uint8_t)AIProcess::GetBoolInSubStructure(pProcess))
    //     {
    //         Actor::SaveSkinFar(this);
    //     }

    TESObjectREFR::Save_Reversed(aChangeFlags, aWriter);

    if (pProcess)
        ; // Skyrim saves the process manager state, but we don't give a shit so skip !

    aWriter.WriteBytes((uint8_t*)&unk194, 4);
    aWriter.WriteBytes((uint8_t*)&headTrackingUpdateDelay, 4);
    aWriter.WriteBytes((uint8_t*)&unk9C, 4);
    // We skip 0x180 as it's not something we care about, some timer related data

    aWriter.WriteBytes((uint8_t*)&unk98, 4);
    // skip A8 - related to timers
    // skip AC - related to timers as well
    aWriter.WriteBytes((uint8_t*)&unkB0, 4);
    // skip E4 - never seen this used
    // skip E8 - same as E4
    aWriter.WriteBytes((uint8_t*)&unk84, 4);
    aWriter.WriteBytes((uint8_t*)&unkA4, 4);
    // skip baseForm->weight
    // skip 12C

    // Save actor state sub_6F0FB0
}

#endif

TP_THIS_FUNCTION(TRemoveSpell, bool, Actor, MagicItem*);
TP_THIS_FUNCTION(TCharacterConstructor, Actor*, Actor);
TP_THIS_FUNCTION(TCharacterConstructor2, Actor*, Actor, uint8_t aUnk);
TP_THIS_FUNCTION(TCharacterDestructor, Actor*, Actor);
TP_THIS_FUNCTION(TAddInventoryItem, void, Actor, TESBoundObject* apItem, ExtraDataList* apExtraData, int32_t aCount, TESObjectREFR* apOldOwner);
TP_THIS_FUNCTION(TPickUpObject, void*, Actor, TESObjectREFR* apObject, int32_t aCount, bool aUnk1, float aUnk2);
TP_THIS_FUNCTION(TDropObject, void*, Actor, void* apResult, TESBoundObject* apObject, ExtraDataList* apExtraData, int32_t aCount, NiPoint3* apLocation, NiPoint3* apRotation);
TP_THIS_FUNCTION(TSetPosition, char, Actor, NiPoint3& acPosition);
TP_THIS_FUNCTION(TActorProcess, char, Actor, float aValue);

using TGetLocation = TESForm*(TESForm*);
static TGetLocation* FUNC_GetActorLocation;

TCharacterConstructor* RealCharacterConstructor;
TCharacterConstructor2* RealCharacterConstructor2;
TCharacterDestructor* RealCharacterDestructor;

static TRemoveSpell* RealRemoveSpell = nullptr;
static TAddInventoryItem* RealAddInventoryItem = nullptr;
static TPickUpObject* RealPickUpObject = nullptr;
static TDropObject* RealDropObject = nullptr;
static TSetPosition* RealSetPosition = nullptr;
static TActorProcess* RealActorProcess = nullptr;

float Actor::GetSpeed() noexcept
{
    static BSFixedString speedSampledStr("SpeedSampled");
    float speed = 0.f;
    animationGraphHolder.GetVariableFloat(&speedSampledStr, &speed);

    return speed;
}

void Actor::SetSpeed(float aSpeed) noexcept
{
    static BSFixedString speedSampledStr("SpeedSampled");
    animationGraphHolder.SetVariableFloat(&speedSampledStr, aSpeed);
}

TESNPC* Actor::GetLeveledPick() const noexcept
{
    const auto* pExtra = static_cast<ExtraLeveledCreature*>(extraData.GetByType(ExtraDataType::LeveledCreature));
    TESActorBase* pTemplate = pExtra ? pExtra->templateBase : nullptr;
    if (!pTemplate || pTemplate->formType != FormType::Npc || pTemplate->IsTemporary())
        return nullptr;

    return static_cast<TESNPC*>(pTemplate);
}

uint16_t Actor::GetLevel() const noexcept
{
    TP_THIS_FUNCTION(TGetLevel, uint16_t, const Actor);
    POINTER_SKYRIMSE(TGetLevel, s_getLevel, 37334);
    return TiltedPhoques::ThisCall(s_getLevel, this);
}

void Actor::ForcePosition(const NiPoint3& acPosition) noexcept
{
    ScopedReferencesOverride recursionGuard;

    bool updateController = true;
    if (GetExtension()->IsRemote() && currentProcess)
    {
        if (auto* pController = currentProcess->GetCharController())
        {
            // A newly created controller may be positioned before ActorProcess.
            // Both SetPositionImpl and the following velocity reset need a step
            updateController = pController->UpdateStepTiming();
        }
    }

    // With no usable step yet, update the reference/3D now; interpolation will
    // catch the controller up once physics timing becomes available
    SetPosition(acPosition, updateController);
}

namespace
{
struct alignas(16) HkVector4
{
    float x;
    float y;
    float z;
    float w;
};

void CollectDynamicRagdollBodies(NiAVObject* apObject, TiltedPhoques::Vector<void*>& aBodies, uint32_t aDepth) noexcept
{
    if (!apObject || aDepth > 64 || aBodies.size() >= 128)
        return;

    // 1.7.104.0 verified helpers:
    //   ID 12923 (0x1401900a0): NiAVObject::GetCollisionObject() -> bhkNiCollisionObject*
    //   ID 20014 (0x1402fa190): bhkNiCollisionObject::GetRigidBody() -> bhkRigidBody*
    //   ID 78109 (0x14105a590): IsDynamicMotionType(const uint32_t*) (motion types 1, 2, 3, 6)
    TP_THIS_FUNCTION(TGetCollisionObject, void*, NiAVObject);
    TP_THIS_FUNCTION(TGetRigidBody, void*, void);
    using TIsDynamicMotionType = bool(const uint32_t*);

    POINTER_SKYRIMSE(TGetCollisionObject, s_getCollisionObject, 12923);
    POINTER_SKYRIMSE(TGetRigidBody, s_getRigidBody, 20014);
    POINTER_SKYRIMSE(TIsDynamicMotionType, s_isDynamicMotionType, 78109);

    auto* const pGetCollisionObject = s_getCollisionObject.Get();
    auto* const pGetRigidBody = s_getRigidBody.Get();
    auto* const pIsDynamicMotionType = s_isDynamicMotionType.Get();
    if (!pGetCollisionObject || !pGetRigidBody || !pIsDynamicMotionType)
        return;

    if (void* pCollision = TiltedPhoques::ThisCall(pGetCollisionObject, apObject))
    {
        if (void* pRigidBody = TiltedPhoques::ThisCall(pGetRigidBody, pCollision))
        {
            // hkpRigidBody* at bhkRigidBody + 0x10; motion.type uint8_t at hkpRigidBody + 0x160
            // (verified in 1.7.104.0 0x140404d65..0x140404d85 and 0x1410588c0)
            const auto* pHkpBody = *reinterpret_cast<const uint8_t* const*>(reinterpret_cast<uintptr_t>(pRigidBody) + 0x10);
            if (pHkpBody)
            {
                const uint32_t cMotionType = pHkpBody[0x160];
                if (pIsDynamicMotionType(&cMotionType))
                {
                    if (std::find(aBodies.begin(), aBodies.end(), pRigidBody) == aBodies.end())
                        aBodies.push_back(pRigidBody);
                }
            }
        }
    }

    if (NiNode* pNode = apObject->AsNode())
    {
        // NiNode::children.data at +0x118, m_firstFree (iteration upper bound) at +0x122
        // (verified in 1.7.104.0 0x14104d799..0x14104d7c0 and 0x14106b8de..0x14106b903)
        auto* const* ppChildren = *reinterpret_cast<NiAVObject* const* const*>(reinterpret_cast<uintptr_t>(pNode) + 0x118);
        const uint16_t cChildBound = *reinterpret_cast<const uint16_t*>(reinterpret_cast<uintptr_t>(pNode) + 0x122);
        if (ppChildren)
        {
            for (uint16_t i = 0; i < cChildBound; ++i)
            {
                if (ppChildren[i])
                    CollectDynamicRagdollBodies(ppChildren[i], aBodies, aDepth + 1);
            }
        }
    }
}
} // namespace

bool Actor::ConvergeDeadRagdollToPosition(const NiPoint3& acTargetPosition) noexcept
{
    if (!IsDead() || !parentCell || !parentCell->loadedCellData)
        return false;

    if (!std::isfinite(acTargetPosition.x) || !std::isfinite(acTargetPosition.y) || !std::isfinite(acTargetPosition.z) ||
        !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        return false;

    NiAVObject* pRoot = GetNiNode();
    if (!pRoot)
        return false;

    NiPoint3 cDelta{};
    cDelta.x = acTargetPosition.x - position.x;
    cDelta.y = acTargetPosition.y - position.y;
    // Small upward clearance margin (~8.5 cm) prevents translated ragdoll limbs from embedding
    // under sloped terrain meshes; zeroed velocity lets Havok settle gently onto the surface.
    cDelta.z = (acTargetPosition.z + ActorNativeGuard::kCorpseTerrainClearanceZ) - position.z;
    if (!std::isfinite(cDelta.x) || !std::isfinite(cDelta.y) || !std::isfinite(cDelta.z))
        return false;

    TiltedPhoques::Vector<void*> bodies;
    bodies.reserve(24);
    CollectDynamicRagdollBodies(pRoot, bodies, 0);

    if (!bodies.empty())
    {
        // 1.7.104.0 verified bhkRigidBody Havok helpers:
        //   ID 78078 (0x1410588c0): bhkRigidBody::GetPosition(hkVector4&) (lockless read on main thread)
        //   ID 78080 (0x141058920): bhkRigidBody::SetPosition(const hkVector4&) (locks bhkWorld, updates motion + broadphase AABB)
        //   ID 78089 (0x141058d70): bhkRigidBody::SetLinearVelocity(const hkVector4&) (locks bhkWorld, activates body)
        //   ID 78090 (0x141058e40): bhkRigidBody::SetAngularVelocity(const hkVector4&) (locks bhkWorld, activates body)
        //   ID 188105 (0x1417fde5c): g_worldScale (0.0142875f, Skyrim -> Havok meters)
        TP_THIS_FUNCTION(TGetBodyPos, HkVector4*, void, HkVector4*);
        TP_THIS_FUNCTION(TSetBodyVec, void, void, const HkVector4*);

        POINTER_SKYRIMSE(TGetBodyPos, s_getBodyPos, 78078);
        POINTER_SKYRIMSE(TSetBodyVec, s_setBodyPos, 78080);
        POINTER_SKYRIMSE(TSetBodyVec, s_setLinearVel, 78089);
        POINTER_SKYRIMSE(TSetBodyVec, s_setAngularVel, 78090);
        POINTER_SKYRIMSE(float, s_worldScale, 188105);

        auto* const pGetBodyPos = s_getBodyPos.Get();
        auto* const pSetBodyPos = s_setBodyPos.Get();
        auto* const pSetLinearVel = s_setLinearVel.Get();
        auto* const pSetAngularVel = s_setAngularVel.Get();
        if (!pGetBodyPos || !pSetBodyPos || !pSetLinearVel || !pSetAngularVel)
            return false;

        const float cWorldScale = (s_worldScale.Get() && *s_worldScale.Get() > 0.f) ? *s_worldScale.Get() : 0.0142875f;
        const HkVector4 cHkDelta{cDelta.x * cWorldScale, cDelta.y * cWorldScale, cDelta.z * cWorldScale, 0.f};
        const HkVector4 cHkZero{0.f, 0.f, 0.f, 0.f};

        size_t translatedCount = 0;
        for (void* pBody : bodies)
        {
            HkVector4 bodyPos{};
            TiltedPhoques::ThisCall(pGetBodyPos, pBody, &bodyPos);
            if (!std::isfinite(bodyPos.x) || !std::isfinite(bodyPos.y) || !std::isfinite(bodyPos.z))
                continue;
            bodyPos.x += cHkDelta.x;
            bodyPos.y += cHkDelta.y;
            bodyPos.z += cHkDelta.z;
            if (!std::isfinite(bodyPos.x) || !std::isfinite(bodyPos.y) || !std::isfinite(bodyPos.z))
                continue;
            TiltedPhoques::ThisCall(pSetBodyPos, pBody, &bodyPos);
            TiltedPhoques::ThisCall(pSetLinearVel, pBody, &cHkZero);
            TiltedPhoques::ThisCall(pSetAngularVel, pBody, &cHkZero);
            ++translatedCount;
        }

        if (translatedCount == 0)
            return false;

        ScopedReferencesOverride recursionGuard;
        SetPosition(acTargetPosition, false);

        spdlog::info(
            "Converged dead ragdoll {:X}: translated {} Havok rigid bodies by ({:.1f}, {:.1f}, {:.1f}) to ({:.1f}, {:.1f}, {:.1f})",
            formID, translatedCount, cDelta.x, cDelta.y, cDelta.z,
            acTargetPosition.x, acTargetPosition.y, acTargetPosition.z);
        return true;
    }

    // Fallback for dead actors without dynamic Havok rigid bodies (e.g. non-ragdoll/keyframed corpses)
    {
        ScopedReferencesOverride recursionGuard;
        SetPosition(acTargetPosition, false);
        Update3DPosition(true);
    }
    spdlog::info(
        "Converged non-ragdoll dead actor {:X} via SetPosition+Update3DPosition to ({:.1f}, {:.1f}, {:.1f})",
        formID, acTargetPosition.x, acTargetPosition.y, acTargetPosition.z);
    return true;
}

void Actor::QueueUpdate() noexcept
{
    auto* pSetting = INISettingCollection::Get()->GetSetting("bUseFaceGenPreprocessedHeads:General");
    const auto originalValue = pSetting->data;
    pSetting->data = 0;

    TP_THIS_FUNCTION(TQueueUpdate, void, Actor, bool);
    POINTER_SKYRIMSE(TQueueUpdate, QueueUpdate, 40255);

    TiltedPhoques::ThisCall(QueueUpdate, this, true);

    pSetting->data = originalValue;
}

GamePtr<Actor> Actor::Create(TESNPC* apBaseForm) noexcept
{
    const auto pPlayer = static_cast<Actor*>(GetById(0x14));
    if (!pPlayer || !pPlayer->parentCell || !pPlayer->parentCell->loadedCellData)
    {
        spdlog::warn("Actor::Create: skipped spawn because player parent cell is null or unloaded (#69)");
        return nullptr;
    }

    auto pActor = New();
    // Prevent saving
    pActor->SetSkipSaveFlag(true);
    pActor->GetExtension()->MarkCreatedReplica();
    pActor->GetExtension()->SetRemote(true);

    auto pCell = pPlayer->parentCell;
    const auto pWorldSpace = pPlayer->GetWorldSpace();

    pActor->SetLevelMod(4);
    pActor->MarkChanged(0x40000000);
    pActor->SetParentCell(pCell);
    pActor->SetObjectReference(apBaseForm);

    auto position = pPlayer->position;
    auto rotation = pPlayer->rotation;

    if (pCell && !(pCell->cellFlags & 1))
        pCell = nullptr;

    ModManager::Get()->Spawn(position, rotation, pCell, pWorldSpace, pActor);

    pActor->ForcePosition(position);

    pActor->GetMagicCaster(MagicSystem::CastingSource::LEFT_HAND);
    pActor->GetMagicCaster(MagicSystem::CastingSource::RIGHT_HAND);
    pActor->GetMagicCaster(MagicSystem::CastingSource::OTHER);

    pActor->flags &= 0xFFDFFFFF;

    return pActor;
}

GamePtr<Actor> Actor::Spawn(uint32_t aBaseFormId) noexcept
{
    TESNPC* pNpc = Cast<TESNPC>(TESForm::GetById(aBaseFormId));
    return Actor::Create(pNpc);
}

void Actor::SetLevelMod(uint32_t aLevel) noexcept
{
    TP_THIS_FUNCTION(TActorSetLevelMod, void, ExtraDataList, uint32_t);
    POINTER_SKYRIMSE(TActorSetLevelMod, realSetLevelMod, 11806);

    const auto pExtraDataList = &extraData;

    TiltedPhoques::ThisCall(realSetLevelMod, pExtraDataList, aLevel);
}

ActorExtension* Actor::GetExtension() noexcept
{
    if (AsExActor())
    {
        return static_cast<ActorExtension*>(AsExActor());
    }

    if (AsExPlayerCharacter())
    {
        return static_cast<ActorExtension*>(AsExPlayerCharacter());
    }

    return nullptr;
}

ExActor* Actor::AsExActor() noexcept
{
    if (formType == Type && this != PlayerCharacter::Get())
        return static_cast<ExActor*>(this);

    return nullptr;
}

ExPlayerCharacter* Actor::AsExPlayerCharacter() noexcept
{
    if (this == PlayerCharacter::Get())
        return static_cast<ExPlayerCharacter*>(this);

    return nullptr;
}

extern thread_local bool g_forceAnimation;
extern thread_local Actor* g_trackedActionActor;
extern thread_local int g_trackedActionResult;

void Actor::SetWeaponDrawnEx(bool aDraw) noexcept
{
    if (IsDead())
        return;

    spdlog::debug("Setting weapon drawn: {:X}:{}, current state: {}", formID, aDraw, actorState.IsWeaponDrawn());

    // When the actor already reports the requested state, flip it so the native call re-issues the
    // draw/sheathe action and forces the animation to sync.
    const bool cAlreadyMatching = actorState.IsWeaponDrawn() == aDraw;
    if (cAlreadyMatching)
    {
        actorState.SetWeaponDrawn(!aDraw);

        spdlog::debug("Setting weapon drawn after update: {:X}:{}, current state: {}", formID, aDraw, actorState.IsWeaponDrawn());
    }

    const bool cPrevForceAnimation = g_forceAnimation;
    Actor* const cpPrevTrackedActor = g_trackedActionActor;
    const int cPrevTrackedResult = g_trackedActionResult;

    g_trackedActionActor = this;
    g_trackedActionResult = -1;
    if (const auto* pExt = GetExtension(); pExt && pExt->IsRemote())
        g_forceAnimation = true;

    SetWeaponDrawn(aDraw);

    const int cActionResult = g_trackedActionResult;
    g_forceAnimation = cPrevForceAnimation;
    g_trackedActionActor = cpPrevTrackedActor;
    g_trackedActionResult = cPrevTrackedResult;

    if (ActorNativeGuard::ShouldRestoreWeaponDrawnAfterForcedCall(cAlreadyMatching, cActionResult))
    {
        // The behavior graph refused the forced action (e.g. "Unequip" while already sheathed), or no action
        // was issued. Restore the stable requested state so the actor does not stay in a transitional state
        // that blocks AI weapon draws after ownership handoff (#810).
        actorState.SetWeaponDrawn(aDraw);

        spdlog::debug("Forced weapon draw action refused, restoring state: {:X}:{}, current state: {}", formID, aDraw, actorState.IsWeaponDrawn());
    }
}

static thread_local bool s_execInitPackage = false;

void Actor::SetPackage(TESPackage* apPackage) noexcept
{
    s_execInitPackage = true;
    PutCreatedPackage(apPackage);
    s_execInitPackage = false;
}

void Actor::SetPlayerRespawnMode(bool aSet) noexcept
{
    SetEssentialEx(aSet);
    // Makes the player go in an unrecoverable bleedout state
    SetNoBleedoutRecovery(aSet);

    if (formID != 0x14)
    {
        auto pPlayerFaction = Cast<TESFaction>(TESForm::GetById(0xDB1));
        SetFactionRank(pPlayerFaction, 1);
    }
}

void Actor::SetEssentialEx(bool aSet) noexcept
{
    SetEssential(aSet);
    TESNPC* pBase = Cast<TESNPC>(baseForm);
    if (pBase)
        pBase->actorData.SetEssential(aSet);
}

void Actor::SetNoBleedoutRecovery(bool aSet) noexcept
{
    TP_THIS_FUNCTION(TSetNoBleedoutRecovery, void, Actor, bool);
    POINTER_SKYRIMSE(TSetNoBleedoutRecovery, s_setNoBleedoutRecovery, 38533);
    TiltedPhoques::ThisCall(s_setNoBleedoutRecovery, this, aSet);
}

void Actor::DispelAllSpells(bool aNow) noexcept
{
    magicTarget.DispelAllSpells(aNow);
}

bool Actor::IsInCombat() const noexcept
{
    PAPYRUS_FUNCTION(bool, Actor, IsInCombat);
    return s_pIsInCombat(this);
}

Actor* Actor::GetCombatTarget() const noexcept
{
    PAPYRUS_FUNCTION(Actor*, Actor, GetCombatTarget);
    return s_pGetCombatTarget(this);
}

// TODO: this is a really hacky solution.
// The internal targeting system should be disabled instead.
void Actor::StartCombatEx(Actor* apTarget) noexcept
{
    if (GetCombatTarget() != apTarget)
    {
        StopCombat();
        StartCombat(apTarget);
    }
}

void Actor::SetCombatTargetEx(Actor* apTarget) noexcept
{
    if (pCombatController)
        pCombatController->SetTarget(apTarget);
}

void Actor::StartCombat(Actor* apTarget) noexcept
{
    PAPYRUS_FUNCTION(void, Actor, StartCombat, Actor*);
    s_pStartCombat(this, apTarget);
}

void Actor::StopCombat() noexcept
{
    PAPYRUS_FUNCTION(void, Actor, StopCombat);
    s_pStopCombat(this);
}

bool Actor::RemoveSpell(MagicItem* apSpell) noexcept
{
    if (!apSpell)
    {
        spdlog::error(__FUNCTION__ ": apSpell is null");
        return false;
    }
    // spdlog::info(__FUNCTION__ ": removing: {} from actor: {}", apSpell->formID, formID);
    return TiltedPhoques::ThisCall(RealRemoveSpell, this, apSpell);
}

bool Actor::HasPerk(uint32_t aPerkFormId) const noexcept
{
    return GetPerkRank(aPerkFormId) != 0;
}

uint8_t Actor::GetPerkRank(uint32_t aPerkFormId) const noexcept
{
    BGSPerk* pPerk = Cast<BGSPerk>(TESForm::GetById(aPerkFormId));
    if (!pPerk)
        return 0;

    TP_THIS_FUNCTION(TGetPerkRank, uint8_t, const Actor, BGSPerk*);
    POINTER_SKYRIMSE(TGetPerkRank, getPerkRank, 37698);

    return TiltedPhoques::ThisCall(getPerkRank, this, pPerk);
}

bool TP_MAKE_THISCALL(HookRemoveSpell, Actor, MagicItem* apSpell)
{
    bool result = TiltedPhoques::ThisCall(RealRemoveSpell, apThis, apSpell);
    if (apThis->GetExtension()->IsLocalPlayer() && result)
    {
        //spdlog::info(__FUNCTION__ ": spell: {}, ID: {} from local player", apSpell->GetName() , apSpell->formID);
       RemoveSpellEvent removalEvent;

        removalEvent.TargetId = apThis->formID;
        removalEvent.SpellId = apSpell->formID;
        World::Get().GetRunner().Trigger(removalEvent);
    }

    return result;
}

Actor* TP_MAKE_THISCALL(HookCharacterConstructor, Actor)
{
    TP_EMPTY_HOOK_PLACEHOLDER;

    TiltedPhoques::ThisCall(RealCharacterConstructor, apThis);

    return apThis;
}

Actor* TP_MAKE_THISCALL(HookCharacterConstructor2, Actor, uint8_t aUnk)
{
    TP_EMPTY_HOOK_PLACEHOLDER;

    TiltedPhoques::ThisCall(RealCharacterConstructor2, apThis, aUnk);

    return apThis;
}

Actor* TP_MAKE_THISCALL(HookCharacterDestructor, Actor)
{
    TP_EMPTY_HOOK_PLACEHOLDER;

    auto pExtension = apThis->GetExtension();

    if (pExtension)
    {
        pExtension->~ActorExtension();
    }

    TiltedPhoques::ThisCall(RealCharacterDestructor, apThis);

    return apThis;
}

GamePtr<Actor> Actor::New() noexcept
{
    auto* const pActor = Memory::Allocate<Actor>();

    TiltedPhoques::ThisCall(RealCharacterConstructor, pActor);

    return {pActor};
}

void Actor::InterruptCast(bool abRefund) noexcept
{
    TP_THIS_FUNCTION(TInterruptCast, void, Actor, bool abRefund);

    POINTER_SKYRIMSE(TInterruptCast, s_interruptCast, 38757);

    TiltedPhoques::ThisCall(s_interruptCast, this, abRefund);
}

TESForm* Actor::GetEquippedWeapon(uint32_t aSlotId) const noexcept
{
    if (currentProcess && currentProcess->middleProcess)
    {
        auto pMiddleProcess = currentProcess->middleProcess;

        if (aSlotId == 0 && pMiddleProcess->leftEquippedObject)
            return pMiddleProcess->leftEquippedObject->pObject;

        else if (aSlotId == 1 && pMiddleProcess->rightEquippedObject)
            return pMiddleProcess->rightEquippedObject->pObject;
    }

    return nullptr;
}

TESForm* Actor::GetEquippedAmmo() const noexcept
{
    if (currentProcess && currentProcess->middleProcess && currentProcess->middleProcess->ammoEquippedObject)
    {
        // TODO: rtti cast to check if is ammo object? or actually, just call AIProcess::GetCurrentAmmo()
        return currentProcess->middleProcess->ammoEquippedObject->pObject;
    }

    return nullptr;
}

// Get owner of a summon or raised corpse
Actor* Actor::GetCommandingActor() const noexcept
{
    if (currentProcess && currentProcess->middleProcess && currentProcess->middleProcess->commandingActor)
    {
        auto handle = currentProcess->middleProcess->commandingActor.handle;
        auto* pOwner = Cast<Actor>(TESObjectREFR::GetByHandle(handle.iBits));
        return pOwner;
    }

    return nullptr;
}

// Get owner of a summon or raised corpse
void Actor::SetCommandingActor(BSPointerHandle<TESObjectREFR> aCommandingActor) noexcept
{
    if (currentProcess && currentProcess->middleProcess)
    {
        currentProcess->middleProcess->commandingActor = aCommandingActor;
        flags2 |= ActorFlags::IS_COMMANDED_ACTOR;
    }
}

bool Actor::IsPlayerSummon() const noexcept
{
    const Actor* pCommandingActor = GetCommandingActor();
    return pCommandingActor && pCommandingActor->formID == 0x14;
}

TESForm* Actor::GetCurrentLocation()
{
    // we use the safe function which also
    // checks the form type
    return FUNC_GetActorLocation(this);
}

Factions Actor::GetFactions() const noexcept
{
    Factions result;

    auto& modSystem = World::Get().GetModSystem();

    auto* pNpc = Cast<TESNPC>(baseForm);
    if (pNpc)
    {
        auto& factions = pNpc->actorData.factions;

        for (auto i = 0u; i < factions.length; ++i)
        {
            Faction faction;

            modSystem.GetServerModId(factions[i].faction->formID, faction.Id);
            faction.Rank = factions[i].rank;

            result.NpcFactions.push_back(faction);
        }
    }

    auto* pChanges = Cast<ExtraFactionChanges>(extraData.GetByType(ExtraDataType::Faction));
    if (pChanges)
    {
        for (auto i = 0u; i < pChanges->entries.length; ++i)
        {
            Faction faction;

            modSystem.GetServerModId(pChanges->entries[i].faction->formID, faction.Id);
            faction.Rank = pChanges->entries[i].rank;

            result.ExtraFactions.push_back(faction);
        }
    }

    return result;
}

ActorValues Actor::GetEssentialActorValues() const noexcept
{
    ActorValues actorValues;

    int essentialValues[] = {ActorValueInfo::kHealth, ActorValueInfo::kStamina, ActorValueInfo::kMagicka};
    for (auto i : essentialValues)
    {
        float value = actorValueOwner.GetValue(i);
        actorValues.ActorValuesList.insert({i, value});
        float maxValue = actorValueOwner.GetPermanentValue(i);
        actorValues.ActorMaxValuesList.insert({i, maxValue});
    }

    return actorValues;
}

float Actor::GetActorValue(uint32_t aId) const noexcept
{
    return actorValueOwner.GetValue(aId);
}

float Actor::GetActorPermanentValue(uint32_t aId) const noexcept
{
    return actorValueOwner.GetPermanentValue(aId);
}

void Actor::SetActorValue(uint32_t aId, float aValue) noexcept
{
    actorValueOwner.SetValue(aId, aValue);
}

void Actor::ForceActorValue(ActorValueOwner::ForceMode aMode, uint32_t aId, float aValue) noexcept
{
    float initialValue = aMode == ActorValueOwner::ForceMode::PERMANENT 
                         ? GetActorPermanentValue(aId)
                         : GetActorValue(aId);

    if (aValue == initialValue)
        return;

    actorValueOwner.ForceCurrent(aMode, aId, aValue - initialValue);
}

Inventory Actor::GetActorInventory() const noexcept
{
    Inventory inventory = GetInventory();

    inventory.CurrentMagicEquipment = GetMagicEquipment();

    return inventory;
}

MagicEquipment Actor::GetMagicEquipment() const noexcept
{
    MagicEquipment equipment;

    auto& modSystem = World::Get().GetModSystem();

    uint32_t mainId = magicItems[0] ? magicItems[0]->formID : 0;
    modSystem.GetServerModId(mainId, equipment.LeftHandSpell);

    uint32_t secondaryId = magicItems[1] ? magicItems[1]->formID : 0;
    modSystem.GetServerModId(secondaryId, equipment.RightHandSpell);

    uint32_t shoutId = equippedShout ? equippedShout->formID : 0;
    modSystem.GetServerModId(shoutId, equipment.Shout);

    return equipment;
}

Inventory Actor::GetEquipment() const noexcept
{
    Inventory inventory = GetInventory();
    inventory.RemoveByFilter([](const auto& entry) { return !entry.IsWorn(); });
    inventory.CurrentMagicEquipment = GetMagicEquipment();
    return inventory;
}

int32_t Actor::GetGoldAmount() const noexcept
{
    TP_THIS_FUNCTION(TGetGoldAmount, int32_t, const Actor);
    POINTER_SKYRIMSE(TGetGoldAmount, s_getGoldAmount, 37527);
    return TiltedPhoques::ThisCall(s_getGoldAmount, this);
}

namespace
{
// Diagnostic only: logs the weapons of an inventory so a duplicated-weapon report (e.g. two axes on a
// foe that used one) can be matched to the exact sync step that produced it.
void LogWeaponEntries(const char* apTag, const uint32_t aActorId, const Inventory& acInventory) noexcept
{
    auto& modSystem = World::Get().GetModSystem();
    int32_t weaponCount = 0;
    int32_t weaponStacks = 0;
    for (const auto& entry : acInventory.Entries)
    {
        const auto* pForm = TESForm::GetById(modSystem.GetGameId(entry.BaseId));
        if (!pForm || pForm->formType != FormType::Weapon)
            continue;

        ++weaponStacks;
        weaponCount += entry.Count;
        spdlog::info("[WeaponLog] {} actor {:X}: weapon {:X} count {} worn {}/{}", apTag, aActorId, pForm->formID, entry.Count, entry.ExtraWorn, entry.ExtraWornLeft);
    }
    spdlog::info("[WeaponLog] {} actor {:X}: {} weapon stack(s), {} weapon(s) total", apTag, aActorId, weaponStacks, weaponCount);
}
} // namespace

void Actor::SetActorInventory(const Inventory& acInventory) noexcept
{
    spdlog::info("Setting inventory for actor {:X}", formID);

    // The UnEquipAll() that used to be here is redundant,
    // as RemoveAllItems() unequips every item if needed.
    // Placing this UnEquipAll() here seems to trigger a Skyrim bug/race.

    Inventory currentInventory = GetActorInventory();

    if (!this->GetExtension()->IsPlayer() && currentInventory.ContainsQuestItems())
        SetInventoryRetainingQuestItems(currentInventory, acInventory);
    else
        SetInventory(acInventory);

    SetMagicEquipment(acInventory.CurrentMagicEquipment);

    LogWeaponEntries("set-incoming", formID, acInventory);
    LogWeaponEntries("set-actual", formID, GetActorInventory());
}

void Actor::SetMagicEquipment(const MagicEquipment& acEquipment) noexcept
{
    auto* pEquipManager = EquipManager::Get();
    auto& modSystem = World::Get().GetModSystem();

    // The owner may have magic from a mod this client doesn't have (e.g. a power a werewolf mod
    // equips after transforming back). Such ids resolve to 0, and equipping a null form leaves the
    // actor with an empty hand/voice entry that combat AI dereferences later (crash in
    // Actor::VisitSpells while building the combat inventory). Skip anything that doesn't resolve.
    const auto equipHandSpell = [&](const GameId& acSpellId, uint32_t aSlot, const char* apHand)
    {
        const uint32_t cSpellId = modSystem.GetGameId(acSpellId);
        auto* pSpell = Cast<MagicItem>(TESForm::GetById(cSpellId));
        if (!pSpell)
        {
            spdlog::warn(
                "Actor {:X}: skipping {} hand spell {:X}:{:X}, not a spell on this client (missing mod?)", formID, apHand, acSpellId.ModId, acSpellId.BaseId);
            return;
        }

        spdlog::debug("Setting {} hand spell: {:X}", apHand, cSpellId);
        pEquipManager->EquipSpell(this, pSpell, aSlot);
    };

    if (acEquipment.LeftHandSpell)
        equipHandSpell(acEquipment.LeftHandSpell, 0, "left");

    if (acEquipment.RightHandSpell)
        equipHandSpell(acEquipment.RightHandSpell, 1, "right");

    if (acEquipment.Shout)
    {
        const uint32_t cShoutId = modSystem.GetGameId(acEquipment.Shout);
        TESForm* pShout = TESForm::GetById(cShoutId);

        // The voice slot holds either a shout or a power (a spell)
        if (!Cast<TESShout>(pShout) && !Cast<MagicItem>(pShout))
        {
            spdlog::warn(
                "Actor {:X}: skipping shout/power {:X}:{:X}, not a shout or power on this client (missing mod?)", formID, acEquipment.Shout.ModId,
                acEquipment.Shout.BaseId);
        }
        else
        {
            spdlog::debug("Setting shout: {:X}", cShoutId);
            pEquipManager->EquipShout(this, pShout);
        }
    }
}

void Actor::SetActorValues(const ActorValues& acActorValues) noexcept
{
    for (auto& value : acActorValues.ActorMaxValuesList)
        ForceActorValue(ActorValueOwner::ForceMode::PERMANENT, value.first, value.second);

    for (auto& value : acActorValues.ActorValuesList)
        ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, value.first, value.second);
}

void Actor::SetFactions(const Factions& acFactions) noexcept
{
    RemoveFromAllFactions();

    auto& modSystem = World::Get().GetModSystem();

    for (auto& entry : acFactions.NpcFactions)
    {
        auto pForm = GetById(modSystem.GetGameId(entry.Id));
        auto pFaction = Cast<TESFaction>(pForm);
        if (pFaction)
        {
            SetFactionRank(pFaction, entry.Rank);
        }
    }

    for (auto& entry : acFactions.ExtraFactions)
    {
        auto pForm = GetById(modSystem.GetGameId(entry.Id));
        auto pFaction = Cast<TESFaction>(pForm);
        if (pFaction)
        {
            SetFactionRank(pFaction, entry.Rank);
        }
    }
}

void Actor::SetFactionRank(const TESFaction* apFaction, int8_t aRank) noexcept
{
    TP_THIS_FUNCTION(TSetFactionRankInternal, void, Actor, const TESFaction*, int8_t);

    POINTER_SKYRIMSE(TSetFactionRankInternal, s_setFactionRankInternal, 37677);

    TiltedPhoques::ThisCall(s_setFactionRankInternal, this, apFaction, aRank);
}

void Actor::SetPlayerTeammate(bool aSet) noexcept
{
    TP_THIS_FUNCTION(TSetPlayerTeammate, void, Actor, bool aSet, bool abCanDoFavor);
    POINTER_SKYRIMSE(TSetPlayerTeammate, setPlayerTeammate, 37717);
    return TiltedPhoques::ThisCall(setPlayerTeammate, this, aSet, true);
}

void Actor::UnEquipAll() noexcept
{
    EquipManager::Get()->UnequipAll(this);

    // Taken from skyrim's code shouts can be two form types apparently
    if (equippedShout && ((int)equippedShout->formType - 41) <= 1)
    {
        EquipManager::Get()->UnEquipShout(this, equippedShout);
        equippedShout = nullptr;
    }
}

void Actor::RemoveFromAllFactions() noexcept
{
    PAPYRUS_FUNCTION(void, Actor, RemoveFromAllFactions);

    s_pRemoveFromAllFactions(this);
}

TP_THIS_FUNCTION(TInitiateMountPackage, bool, Actor, Actor* apMount);
static TInitiateMountPackage* RealInitiateMountPackage = nullptr;

bool Actor::InitiateMountPackage(Actor* apMount) noexcept
{
    return TiltedPhoques::ThisCall(RealInitiateMountPackage, this, apMount);
}

void Actor::ExitFurniture(bool aInstant) noexcept
{
    // Verified 1.7.104.0 Actor::ExitFurniture (ID 38697, VA 0x1406d2a40) dispatches furniture-exit
    // TESActionData through ActorMediator::PerformAction (ID 38949) and clears occupiedFurniture/sitSleepState.
    // Scope g_forceAnimation ONLY for remote actors so HookPerformAction allows the exit animation without
    // suppressing upstream actions on local actors.
    ScopedReferencesOverride recursionGuard;
    const bool cPrevForceAnimation = g_forceAnimation;
    if (const auto* pExt = GetExtension(); pExt && pExt->IsRemote())
        g_forceAnimation = true;

    TP_THIS_FUNCTION(TExitFurniture, void, Actor, bool);
    POINTER_SKYRIMSE(TExitFurniture, s_exitFurniture, 38697);
    TiltedPhoques::ThisCall(s_exitFurniture, this, aInstant);

    g_forceAnimation = cPrevForceAnimation;
}

void Actor::GenerateMagicCasters() noexcept
{
    using CS = MagicSystem::CastingSource;

    for (int i = 0; i < 4; i++)
    {
        if (casters[i] == nullptr)
            casters[i] = Cast<ActorMagicCaster>(GetMagicCaster(static_cast<CS>(i)));
    }
}

bool Actor::IsDead() const noexcept
{
    PAPYRUS_FUNCTION(bool, Actor, IsDead);

    return s_pIsDead(this);
}

bool Actor::IsDragon() const noexcept
{
    const ActorExtension* pExtension = const_cast<Actor*>(this)->GetExtension();
    return BehaviorVar::IsDragon(pExtension->GraphDescriptorHash);
}

bool Actor::IsOnMount() const noexcept
{
    PAPYRUS_FUNCTION(bool, Actor, IsOnMount);
    return s_pIsOnMount(this);
}

bool Actor::IsEssentialEx() const noexcept
{
    if (IsEssential())
        return true;

    const TESNPC* pBase = Cast<TESNPC>(baseForm);
    return pBase && pBase->actorData.IsEssential();
}

void Actor::Kill(Actor* apKiller) noexcept
{
    // Never kill players
    ActorExtension* pExtension = GetExtension();
    if (pExtension->IsPlayer())
        return;

    LogWeaponEntries("kill-to-match", formID, GetActorInventory());

    // 1.7.104.0 Actor::KillImpl (vtable 0x10E, 0x1406a9e50) dispatches internal TESActionData through
    // ActorMediator::PerformAction; enable g_forceAnimation ONLY for remote actors so HookPerformAction
    // allows it on remote replicas while local actors still emit upstream death actions normally.
    const bool cPrevForceAnimation = g_forceAnimation;
    if (pExtension->IsRemote())
        g_forceAnimation = true;
    KillImpl(apKiller, 100.f, true, true);
    g_forceAnimation = cPrevForceAnimation;

    // Papyrus kill will not go through if it is queued by a kill move
    /*
    PAPYRUS_FUNCTION(void, Actor, Kill, void*);
    s_pKill(this, NULL);
    */
}

void Actor::Reset() noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(void, ObjectReference, Reset, int, TESObjectREFR*);

    s_pReset(this, 0, nullptr);
}

bool Actor::PlayIdle(TESIdleForm* apIdle) noexcept
{
    PAPYRUS_FUNCTION(bool, Actor, PlayIdle, TESIdleForm*);
    return s_pPlayIdle(this, apIdle);
}

void Actor::Respawn() noexcept
{
    Resurrect(false);
    Reset();
}

bool Actor::IsVampireLord() const noexcept
{
    return race && race->formID == 0x200283A;
}

extern thread_local bool g_forceAnimation;

void Actor::FixVampireLordModel() noexcept
{
    TESBoundObject* pLordArmor = Cast<TESBoundObject>(TESForm::GetById(0x2011a84));
    if (!pLordArmor)
        return;

    {
        ScopedInventoryOverride _;
        AddObjectToContainer(pLordArmor, nullptr, 1, nullptr);
    }

    EquipManager::Get()->Equip(this, pLordArmor, nullptr, 1, nullptr, false, true, false, false);

    g_forceAnimation = true;

    BSFixedString str("isLevitating");
    uint32_t isLevitating = GetAnimationVariableInt(&str);
    spdlog::critical("isLevitating {}", isLevitating);

    // By default, a loaded vampire lord is not levitating.
    if (isLevitating)
    {
        BSFixedString levitation("LevitationToggle");
        SendAnimationEvent(&levitation);
    }

    // TODO: weapon draw code does not seem to take care of this
    //BSFixedString weapEquip("WeapEquip");
    //SendAnimationEvent(&weapEquip);

    g_forceAnimation = false;
}

char TP_MAKE_THISCALL(HookSetPosition, Actor, NiPoint3& aPosition)
{
    // Don't interfere with null/non-actor references, the player, or our own overridden calls.
    // Check formType BEFORE calling GetExtension() or IsDead() because ID 19790 is TESObjectREFR::SetPosition.
    if (!apThis || apThis->formType != Actor::Type || apThis == PlayerCharacter::Get() || ScopedReferencesOverride::IsOverriden())
        return TiltedPhoques::ThisCall(RealSetPosition, apThis, aPosition);

    const auto pExtension = apThis->GetExtension();
    if (!pExtension || !pExtension->IsRemote())
        return TiltedPhoques::ThisCall(RealSetPosition, apThis, aPosition);

    if (ActorNativeGuard::ShouldBlockRemoteSetPosition(true, apThis->IsDead(), false))
        return 1;

    // EVB-REV-V1-STAB026-01 F1: dead remote actors take the exact native ID 19790 path (just like
    // local actors) instead of upgrading to virtual Actor::SetPosition(aPosition, false) which writes
    // Get3D()->local.translate without scenegraph locking.
    return TiltedPhoques::ThisCall(RealSetPosition, apThis, aPosition);
}

TP_THIS_FUNCTION(TForceState, void, Actor, const NiPoint3&, float, float, TESObjectCELL*, TESWorldSpace*, bool);
static TForceState* RealForceState = nullptr;

void TP_MAKE_THISCALL(HookForceState, Actor, const NiPoint3& acPosition, float aX, float aZ, TESObjectCELL* apCell, TESWorldSpace* apWorldSpace, bool aUnkBool)
{
    /*const auto pNpc = Cast<TESNPC>(apThis->baseForm);
    if (pNpc)
    {
        spdlog::info("For TESNPC: {}, spawn at {} {} {}", pNpc->fullName.value, apPosition->m_x, apPosition->m_y,
                     apPosition->m_z);
    }*/

    // if (apThis != PlayerCharacter::Get())
    //     return;

    return TiltedPhoques::ThisCall(RealForceState, apThis, acPosition, aX, aZ, apCell, apWorldSpace, aUnkBool);
}

TP_THIS_FUNCTION(TSpawnActorInWorld, bool, Actor);
static TSpawnActorInWorld* RealSpawnActorInWorld = nullptr;

// TODO: this isn't SpawnActorInWorld, this is TESObjectREFR::UpdateReference3D()
bool TP_MAKE_THISCALL(HookSpawnActorInWorld, Actor)
{
    const auto* pNpc = Cast<TESNPC>(apThis->baseForm);
    if (pNpc)
    {
        spdlog::info("Spawn Actor: {:X}, and NPC {}", apThis->formID, pNpc->fullName.value);
    }

    return TiltedPhoques::ThisCall(RealSpawnActorInWorld, apThis);
}

TP_THIS_FUNCTION(TDamageActor, bool, Actor, float aDamage, Actor* apHitter, bool aKillMove);
static TDamageActor* RealDamageActor = nullptr;

// TODO: this is flawed, since it does not account for invulnerable actors
bool TP_MAKE_THISCALL(HookDamageActor, Actor, float aDamage, Actor* apHitter, bool aKillMove)
{
    if (apHitter)
        World::Get().GetRunner().Trigger(HitEvent(apHitter->formID, apThis->formID));

    float realDamage = GameplayFormulas::CalculateRealDamage(apThis, aDamage, aKillMove);

    float currentHealth = apThis->GetActorValue(ActorValueInfo::kHealth);
    bool wouldKill = (currentHealth - realDamage) <= 0.f;

    const auto* pExHittee = apThis->GetExtension();
    if (pExHittee->IsLocalPlayer())
    {
        if (!World::Get().GetServerSettings().PvpEnabled)
        {
            if (apHitter && apHitter->GetExtension()->IsRemotePlayer())
                return false;
        }

        World::Get().GetRunner().Trigger(HealthChangeEvent(apThis->formID, -realDamage));
        return TiltedPhoques::ThisCall(RealDamageActor, apThis, aDamage, apHitter, aKillMove);
    }
    else if (pExHittee->IsRemotePlayer())
    {
        return wouldKill;
    }

    if (apHitter)
    {
        const auto* pExHitter = apHitter->GetExtension();
        if (pExHitter->IsLocalPlayer())
        {
            const bool cFloored = !ActorNativeGuard::ShouldApplyHitNatively(pExHittee->IsRemote(), apThis->IsDead(), wouldKill);
            World::Get().GetRunner().Trigger(HealthChangeEvent(apThis->formID, -realDamage, cFloored));
            if (cFloored)
            {
                // AUD-CMB-01/03: the owner applies this delta natively and decides death or essential bleedout; its
                // NotifyDeathStateChange kills this copy. Lower the copy without crossing zero, exactly as a broadcast
                // delta would, and report the would-kill result as for every other hit not applied natively here.
                apThis->ForceActorValue(ActorValueOwner::ForceMode::DAMAGE, ActorValueInfo::kHealth,
                                        ActorNativeGuard::RemoteHealthAfterChange(false, currentHealth - realDamage));
                return wouldKill;
            }
            // 1.7.104.0 RealDamageActor (ID 37335) -> RestoreActorValue -> KillImpl dispatches ActionRagdollInstant
            // via ActorMediator::PerformAction (ID 38949). Lethal blows on living remote actors returned above; this
            // keeps the previous forced-animation scope for hits on remote corpses.
            const bool cAllowRemoteKillAnim = pExHittee->IsRemote() && wouldKill;
            const bool cPrevForceAnimation = g_forceAnimation;
            if (cAllowRemoteKillAnim)
                g_forceAnimation = true;
            const bool cResult = TiltedPhoques::ThisCall(RealDamageActor, apThis, aDamage, apHitter, aKillMove);
            g_forceAnimation = cPrevForceAnimation;
            return cResult;
        }
        if (pExHitter->IsRemotePlayer())
        {
            return wouldKill;
        }
    }

    if (pExHittee->IsLocal())
    {
        World::Get().GetRunner().Trigger(HealthChangeEvent(apThis->formID, -realDamage));
        return TiltedPhoques::ThisCall(RealDamageActor, apThis, aDamage, apHitter, aKillMove);
    }
    else
    {
        return wouldKill;
    }
}

TP_THIS_FUNCTION(TApplyActorEffect, void, ActiveEffect, Actor* apTarget, float aEffectValue, unsigned int unk1);
static TApplyActorEffect* RealApplyActorEffect = nullptr;

void TP_MAKE_THISCALL(HookApplyActorEffect, ActiveEffect, Actor* apTarget, float aEffectValue, unsigned int unk1)
{
    const auto* pValueModEffect = Cast<ValueModifierEffect>(apThis);

    if (pValueModEffect)
    {
        if (pValueModEffect->actorValueIndex == ActorValueInfo::kHealth && aEffectValue > 0.0f)
        {
            if (apTarget && apTarget->GetExtension())
            {
                const auto pExTarget = apTarget->GetExtension();
                if (pExTarget->IsLocal())
                {
                    World::Get().GetRunner().Trigger(HealthChangeEvent(apTarget->formID, aEffectValue));
                    return TiltedPhoques::ThisCall(RealApplyActorEffect, apThis, apTarget, aEffectValue, unk1);
                }
                return;
            }
        }
    }

    return TiltedPhoques::ThisCall(RealApplyActorEffect, apThis, apTarget, aEffectValue, unk1);
}

TP_THIS_FUNCTION(TRegenAttributes, void*, Actor, int aId, float regenValue);
static TRegenAttributes* RealRegenAttributes = nullptr;

void* TP_MAKE_THISCALL(HookRegenAttributes, Actor, int aId, float aRegenValue)
{
    if (aId != ActorValueInfo::kHealth)
    {
        return TiltedPhoques::ThisCall(RealRegenAttributes, apThis, aId, aRegenValue);
    }

    const auto* pExTarget = apThis->GetExtension();
    if (pExTarget->IsRemote())
    {
        return 0;
    }

    World::Get().GetRunner().Trigger(HealthChangeEvent(apThis->formID, aRegenValue));
    return TiltedPhoques::ThisCall(RealRegenAttributes, apThis, aId, aRegenValue);
}

void TP_MAKE_THISCALL(HookAddInventoryItem, Actor, TESBoundObject* apItem, ExtraDataList* apExtraData, int32_t aCount, TESObjectREFR* apOldOwner)
{
    const bool cOverridden = ScopedInventoryOverride::IsOverriden();
    const bool cTrace = spdlog::should_log(spdlog::level::debug) && apItem != nullptr;
    const uint32_t cOldOwnerFormId = apOldOwner ? apOldOwner->formID : 0u;
    const int64_t cBefore = cTrace ? apThis->SafeGetItemCountInInventory(apItem) : 0;
    Inventory::Entry tracedEntry{};

    InventoryMutation::Tracker::Capture capture;
    const bool cSuppressedByTransfer = !cOverridden && apItem != nullptr &&
        TESObjectREFR::TrySuppressNestedInventoryAdd(apThis->formID, cOldOwnerFormId, apItem->formID, apExtraData, aCount);
    if (!cSuppressedByTransfer && ActorNativeGuard::ShouldEmitInventoryHookEvent(cOverridden))
    {
        auto& modSystem = World::Get().GetModSystem();

        Inventory::Entry item{};
        modSystem.GetServerModId(apItem->formID, item.BaseId);
        item.Count = aCount;

        if (apExtraData)
            apThis->GetItemFromExtraData(item, apExtraData);

        if (cTrace)
            tracedEntry = item;

        QueueActorInventoryChange(capture, apThis, InventoryChangeEvent(apThis->formID, std::move(item)), apOldOwner);
    }

    TiltedPhoques::ThisCall(RealAddInventoryItem, apThis, apItem, apExtraData, aCount, apOldOwner);

    if (cTrace)
    {
        const int64_t cAfter = apThis->SafeGetItemCountInInventory(apItem);
        const uint64_t cSession = World::Get().GetRunner().CaptureSession();
        spdlog::debug(
            "inv_hook_trace hook=actor_add corr={} override={} suppressed={} session={} dst={:X} old_owner={:X} item={:X} req={} before={} after={} delta={} partial={} hp={:.2f} ench={:X}:{:X} soul={} quest={}",
            TESObjectREFR::GetActiveInventoryTransferCorrelationId(), cOverridden, cSuppressedByTransfer, cSession, apThis->formID, cOldOwnerFormId,
            apItem->formID, aCount, cBefore, cAfter, cAfter - cBefore, (cAfter - cBefore) != aCount,
            tracedEntry.ExtraHealth, tracedEntry.ExtraEnchantId.ModId, tracedEntry.ExtraEnchantId.BaseId,
            tracedEntry.ExtraSoulLevel, tracedEntry.IsQuestItem);
    }
}

void* TP_MAKE_THISCALL(HookPickUpObject, Actor, TESObjectREFR* apObject, int32_t aCount, bool aUnk1, float aUnk2)
{
    const bool cOverridden = ScopedInventoryOverride::IsOverriden();
    TESForm* const cpBaseForm = apObject ? apObject->baseForm : nullptr;
    const uint32_t cObjFormId = apObject ? apObject->formID : 0u;
    const bool cObjTemp = apObject && apObject->IsTemporary();
    const bool cTrace = spdlog::should_log(spdlog::level::debug) && cpBaseForm != nullptr;
    const int64_t cBefore = cTrace ? apThis->SafeGetItemCountInInventory(cpBaseForm) : 0;

    InventoryMutation::Tracker::Capture capture;
    if (ActorNativeGuard::ShouldEmitInventoryHookEvent(cOverridden) && cpBaseForm)
    {
        auto& modSystem = World::Get().GetModSystem();

        Inventory::Entry item{};
        modSystem.GetServerModId(cpBaseForm->formID, item.BaseId);
        item.Count = aCount;

        if (apObject->GetExtraDataList())
            apThis->GetItemFromExtraData(item, apObject->GetExtraDataList());

        // This is here so that objects that are picked up on both clients, aka non temps, are synced through activation sync.
        // The inventory change event should always be sent to the server, otherwise the server inventory won't be updated.
        bool shouldUpdateClients = cObjTemp && !ScopedActivateOverride::IsOverriden();

        QueueActorInventoryChange(capture, apThis, InventoryChangeEvent(apThis->formID, std::move(item), false, shouldUpdateClients));
    }

    void* pRet = TiltedPhoques::ThisCall(RealPickUpObject, apThis, apObject, aCount, aUnk1, aUnk2);

    // Do NOT dereference apObject after RealPickUpObject returns: temp refs may be destroyed/recycled inline.
    if (cTrace)
    {
        const int64_t cAfter = apThis->SafeGetItemCountInInventory(cpBaseForm);
        const uint64_t cSession = World::Get().GetRunner().CaptureSession();
        spdlog::debug(
            "inv_hook_trace hook=actor_pickup override={} session={} actor={:X} obj={:X} temp={} item={:X} req={} before={} after={} delta={} partial={}",
            cOverridden, cSession, apThis->formID, cObjFormId, cObjTemp,
            cpBaseForm->formID, aCount, cBefore, cAfter, cAfter - cBefore, (cAfter - cBefore) != aCount);
    }

    return pRet;
}

void Actor::PickUpObject(TESObjectREFR* apObject, int32_t aCount, bool aUnk1, float aUnk2) noexcept
{
    TiltedPhoques::ThisCall(RealPickUpObject, this, apObject, aCount, aUnk1, aUnk2);
}

void* TP_MAKE_THISCALL(HookDropObject, Actor, void* apResult, TESBoundObject* apObject, ExtraDataList* apExtraData, int32_t aCount, NiPoint3* apLocation, NiPoint3* apRotation)
{
    const bool cOverridden = ScopedInventoryOverride::IsOverriden();
    const bool cTrace = spdlog::should_log(spdlog::level::debug) && apObject != nullptr;
    const int64_t cBefore = cTrace ? apThis->SafeGetItemCountInInventory(apObject) : 0;

    InventoryMutation::Tracker::Capture capture;
    if (ActorNativeGuard::ShouldEmitInventoryHookEvent(cOverridden))
    {
        auto& modSystem = World::Get().GetModSystem();

        Inventory::Entry item{};
        modSystem.GetServerModId(apObject->formID, item.BaseId);
        item.Count = -aCount;

        if (apExtraData)
            apThis->GetItemFromExtraData(item, apExtraData);

        QueueActorInventoryChange(capture, apThis, InventoryChangeEvent(apThis->formID, std::move(item), true));
    }

    ScopedInventoryOverride _;

    void* pRet = TiltedPhoques::ThisCall(RealDropObject, apThis, apResult, apObject, apExtraData, aCount, apLocation, apRotation);

    if (cTrace)
    {
        const int64_t cAfter = apThis->SafeGetItemCountInInventory(apObject);
        const uint64_t cSession = World::Get().GetRunner().CaptureSession();
        spdlog::debug(
            "inv_hook_trace hook=actor_drop override={} session={} actor={:X} item={:X} req={} before={} after={} delta={} partial={}",
            cOverridden, cSession, apThis->formID, apObject->formID, aCount, cBefore, cAfter, cAfter - cBefore, (cBefore - cAfter) != aCount);
    }

    return pRet;
}

void Actor::DropOrPickUpObject(const Inventory::Entry& arEntry, NiPoint3* apLocation, NiPoint3* apRotation) noexcept
{
    ExtraDataList* pExtraData = GetExtraDataFromItem(arEntry);

    ModSystem& modSystem = World::Get().GetModSystem();

    uint32_t objectId = modSystem.GetGameId(arEntry.BaseId);
    TESBoundObject* pObject = Cast<TESBoundObject>(TESForm::GetById(objectId));
    if (!pObject)
    {
        spdlog::warn("Object to drop not found, {:X}:{:X}.", arEntry.BaseId.ModId, arEntry.BaseId.BaseId);
        return;
    }

    if (arEntry.Count < 0)
        DropObject(pObject, pExtraData, -arEntry.Count, apLocation, apRotation);
    // TODO: pick up
}

void Actor::DropObject(TESBoundObject* apObject, ExtraDataList* apExtraData, int32_t aCount, NiPoint3* apLocation, NiPoint3* apRotation) noexcept
{
    spdlog::debug("Dropping object, form id: {:X}, count: {}, actor: {:X}", apObject->formID, aCount, formID);
    BSPointerHandle<TESObjectREFR> result{};
    TiltedPhoques::ThisCall(RealDropObject, this, &result, apObject, apExtraData, aCount, apLocation, apRotation);

    // The engine returns no reference when the actor does not hold the item (for example, a remote copy whose inventory
    // never saw a ground pickup, which is not synchronized yet). That used to fail silently and the drop never appeared.
    TESObjectREFR* const pDropped = TESObjectREFR::GetByHandle(result.handle.iBits);
    if (!pDropped)
        spdlog::warn("Dropping object {:X} (count {}) from actor {:X} produced no reference; the item may be missing from this actor's inventory.", apObject->formID, aCount, formID);
}

TP_THIS_FUNCTION(TUpdateDetectionState, void, ActorKnowledge, void*);
static TUpdateDetectionState* RealUpdateDetectionState = nullptr;

void TP_MAKE_THISCALL(HookUpdateDetectionState, ActorKnowledge, void* apState)
{
    auto pOwner = TESObjectREFR::GetByHandle(apThis->hOwner);
    auto pTarget = TESObjectREFR::GetByHandle(apThis->hTarget);

    if (pOwner && pTarget)
    {
        auto pOwnerActor = Cast<Actor>(pOwner);
        auto pTargetActor = Cast<Actor>(pTarget);
        if (pOwnerActor && pTargetActor)
        {
            if (pOwnerActor->GetExtension()->IsRemotePlayer() && pTargetActor->GetExtension()->IsLocalPlayer())
            {
                spdlog::debug("Cancelling detection from remote player to local player, owner: {:X}, target: {:X}", pOwner->formID, pTarget->formID);
                return;
            }
        }
    }

    return TiltedPhoques::ThisCall(RealUpdateDetectionState, apThis, apState);
}

struct DialogueItem;

// TODO: This is an AIProcess function
TP_THIS_FUNCTION(TProcessResponse, uint64_t, void, DialogueItem* apVoice, Actor* apTalkingActor, Actor* apTalkedToActor);
static TProcessResponse* RealProcessResponse = nullptr;

uint64_t TP_MAKE_THISCALL(HookProcessResponse, void, DialogueItem* apVoice, Actor* apTalkingActor, Actor* apTalkedToActor)
{
    if (apTalkingActor)
    {
        if (apTalkingActor->GetExtension()->IsRemotePlayer())
            return 0;
    }
    return TiltedPhoques::ThisCall(RealProcessResponse, apThis, apVoice, apTalkingActor, apTalkedToActor);
}

bool TP_MAKE_THISCALL(HookInitiateMountPackage, Actor, Actor* apMount)
{
    if (apMount && apThis->GetExtension()->IsLocal())
        World::Get().GetRunner().Trigger(MountEvent(apThis->formID, apMount->formID));

    return TiltedPhoques::ThisCall(RealInitiateMountPackage, apThis, apMount);
}

TP_THIS_FUNCTION(TUnequipObject, void, Actor, void* apUnk1, TESBoundObject* apObject, int32_t aUnk2, void* apUnk3);
static TUnequipObject* RealUnequipObject = nullptr;

void TP_MAKE_THISCALL(HookUnequipObject, Actor, void* apUnk1, TESBoundObject* apObject, int32_t aUnk2, void* apUnk3)
{
    TiltedPhoques::ThisCall(RealUnequipObject, apThis, apUnk1, apObject, aUnk2, apUnk3);
}

// Returns a float in xmm0, 0 when nothing was played. Callers check it for -1.0 (lip file failed to load).
TP_THIS_FUNCTION(TSpeakSoundFunction, float, Actor, const char* apName, uint32_t* a3, uint32_t a4, uint32_t a5, uint32_t a6, uint64_t a7, uint64_t a8, uint64_t a9, bool a10, uint64_t a11, bool a12, bool a13, bool a14);
static TSpeakSoundFunction* RealSpeakSoundFunction = nullptr;

float TP_MAKE_THISCALL(HookSpeakSoundFunction, Actor, const char* apName, uint32_t* a3, uint32_t a4, uint32_t a5, uint32_t a6, uint64_t a7, uint64_t a8, uint64_t a9, bool a10, uint64_t a11, bool a12, bool a13, bool a14)
{
    spdlog::debug("a3: {:X}, a4: {}, a5: {}, a6: {}, a7: {}, a8: {:X}, a9: {:X}, a10: {}, a11: {:X}, a12: {}, a13: {}, a14: {}", (uint64_t)a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14);

    // The player having the conversation may not own this NPC. Ambient
    // speech still comes only from the actor's simulation owner.
    const bool cIsPlayerDialogue = MenuTopicManager::IsPlayerDialogueSpeaker(apThis);
    const bool cShouldSync = apThis->GetExtension()->IsLocal() || cIsPlayerDialogue;

    // Lines from a scene let other clients that play the same scene skip them, unless their copy is stuck in an earlier
    // phase. Menu dialogue always plays.
    BGSScene* pScene = cIsPlayerDialogue ? nullptr : apThis->GetCurrentScene();
    uint32_t sceneId = 0;
    uint32_t scenePhase = 0;
    if (pScene && pScene->isPlaying)
    {
        sceneId = pScene->formID;
        scenePhase = pScene->currentPhaseIndex;
    }

    if (cShouldSync)
        World::Get().GetRunner().Trigger(DialogueEvent(apThis->formID, apName, sceneId, scenePhase));

    return TiltedPhoques::ThisCall(RealSpeakSoundFunction, apThis, apName, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14);
}

void Actor::SpeakSound(const char* pFile)
{
    uint32_t handle[3]{};
    handle[0] = -1;
    TiltedPhoques::ThisCall(RealSpeakSoundFunction, this, pFile, handle, 0, 0x32, 0, 0, 0, 0, 0, 0, 0, 1, 1);
}

char TP_MAKE_THISCALL(HookActorProcess, Actor, float aDeltaTime)
{
    // Suppress local movement for remote actors, but preserve controller timing.
    if (apThis->GetExtension()->IsRemote())
    {
        if (apThis->currentProcess)
        {
            if (auto* pController = apThis->currentProcess->GetCharController())
                pController->UpdateStepTiming(aDeltaTime);
        }
        return 0;
    }

    return TiltedPhoques::ThisCall(RealActorProcess, apThis, aDeltaTime);
}

TP_THIS_FUNCTION(TAddDeathItems, void, Actor);
static TAddDeathItems* RealAddDeathItems = nullptr;

void TP_MAKE_THISCALL(HookAddDeathItems, Actor)
{
    if (apThis->GetExtension()->IsRemote())
        return;

    // The game only skips reanimated corpses. A summon vanishes when it dies, so its death items (a flame atronach's
    // fire salts) would only be synced to the server and the other players for a body nobody can loot.
    if (apThis->IsCommandedActor())
        return;

    TiltedPhoques::ThisCall(RealAddDeathItems, apThis);
}

TP_THIS_FUNCTION(TIsFleeing, bool, Actor);
static TIsFleeing* RealIsFleeing = nullptr;

bool TP_MAKE_THISCALL(HookIsFleeing, Actor)
{
    // TODO: Player or RemotePlayer? Can players be in fleeing mode in skyrim?
    // TODO: investigate why the flee flag is set at all on remote players sometimes.
    if (apThis->GetExtension()->IsPlayer())
        return false;
    
    return TiltedPhoques::ThisCall(RealIsFleeing, apThis);
}

static TiltedPhoques::Initializer s_actorHooks(
    []()
    {
        POINTER_SKYRIMSE(TActorProcess, s_actorProcess, 37356);
        POINTER_SKYRIMSE(TSetPosition, s_setPosition, 19790);
        POINTER_SKYRIMSE(TRemoveSpell, s_removeSpell, 38717);
        POINTER_SKYRIMSE(TCharacterConstructor, s_characterCtor, 40245);
        POINTER_SKYRIMSE(TCharacterConstructor2, s_characterCtor2, 40246);
        POINTER_SKYRIMSE(TCharacterDestructor, s_characterDtor, 37175);
        POINTER_SKYRIMSE(TGetLocation, s_GetActorLocation, 19812);
        POINTER_SKYRIMSE(TForceState, s_ForceState, 37313);
        POINTER_SKYRIMSE(TSpawnActorInWorld, s_SpawnActorInWorld, 19742);
        POINTER_SKYRIMSE(TDamageActor, s_damageActor, 37335);
        POINTER_SKYRIMSE(TApplyActorEffect, s_applyActorEffect, 35086);
        POINTER_SKYRIMSE(TRegenAttributes, s_regenAttributes, 37448);
        POINTER_SKYRIMSE(TAddInventoryItem, s_addInventoryItem, 37525);
        POINTER_SKYRIMSE(TPickUpObject, s_pickUpObject, 37521);
        POINTER_SKYRIMSE(TDropObject, s_dropObject, 40454);
        POINTER_SKYRIMSE(TUpdateDetectionState, s_updateDetectionState, 42704);
        POINTER_SKYRIMSE(TProcessResponse, s_processResponse, 39643);
        POINTER_SKYRIMSE(TInitiateMountPackage, s_initiateMountPackage, 37905);
        POINTER_SKYRIMSE(TUnequipObject, s_unequipObject, 37975);
        POINTER_SKYRIMSE(TSpeakSoundFunction, s_speakSoundFunction, 37542);
        POINTER_SKYRIMSE(TAddDeathItems, addDeathItems, 37198);
        POINTER_SKYRIMSE(TIsFleeing, isFleeing, 37577);

        RealActorProcess = s_actorProcess.Get();
        RealSetPosition = s_setPosition.Get();
        RealRemoveSpell = s_removeSpell.Get();
        FUNC_GetActorLocation = s_GetActorLocation.Get();
        RealCharacterConstructor = s_characterCtor.Get();
        RealCharacterConstructor2 = s_characterCtor2.Get();
        RealForceState = s_ForceState.Get();
        RealSpawnActorInWorld = s_SpawnActorInWorld.Get();
        RealDamageActor = s_damageActor.Get();
        RealApplyActorEffect = s_applyActorEffect.Get();
        RealRegenAttributes = s_regenAttributes.Get();
        RealAddInventoryItem = s_addInventoryItem.Get();
        RealPickUpObject = s_pickUpObject.Get();
        RealDropObject = s_dropObject.Get();
        RealUpdateDetectionState = s_updateDetectionState.Get();
        RealProcessResponse = s_processResponse.Get();
        RealInitiateMountPackage = s_initiateMountPackage.Get();
        RealUnequipObject = s_unequipObject.Get();
        RealSpeakSoundFunction = s_speakSoundFunction.Get();
        RealAddDeathItems = addDeathItems.Get();
        RealIsFleeing = isFleeing.Get();

        TP_HOOK(&RealActorProcess, HookActorProcess);
        TP_HOOK(&RealSetPosition, HookSetPosition);
        TP_HOOK(&RealRemoveSpell, HookRemoveSpell);
        TP_HOOK(&RealCharacterConstructor, HookCharacterConstructor);
        TP_HOOK(&RealCharacterConstructor2, HookCharacterConstructor2);
        TP_HOOK(&RealForceState, HookForceState);
        TP_HOOK(&RealSpawnActorInWorld, HookSpawnActorInWorld);
        TP_HOOK(&RealDamageActor, HookDamageActor);
        TP_HOOK(&RealApplyActorEffect, HookApplyActorEffect);
        TP_HOOK(&RealRegenAttributes, HookRegenAttributes);
        TP_HOOK(&RealAddInventoryItem, HookAddInventoryItem);
        TP_HOOK(&RealPickUpObject, HookPickUpObject);
        TP_HOOK(&RealDropObject, HookDropObject);
        TP_HOOK(&RealUpdateDetectionState, HookUpdateDetectionState);
        TP_HOOK(&RealProcessResponse, HookProcessResponse);
        TP_HOOK(&RealInitiateMountPackage, HookInitiateMountPackage);
        TP_HOOK(&RealUnequipObject, HookUnequipObject);
        TP_HOOK(&RealSpeakSoundFunction, HookSpeakSoundFunction);
        TP_HOOK(&RealAddDeathItems, HookAddDeathItems);
        TP_HOOK(&RealIsFleeing, HookIsFleeing);
    });
