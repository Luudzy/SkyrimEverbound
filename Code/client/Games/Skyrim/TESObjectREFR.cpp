#include <TiltedOnlinePCH.h>

#include <Games/References.h>
#include <Games/Overrides.h>

#include <World.h>
#include <Services/PapyrusService.h>
#include <Events/ActivateEvent.h>
#include <Services/InventoryMutation.h>
#include <Events/ScriptAnimationEvent.h>
#include <Events/LockChangeEvent.h>

#include <ExtraData/ExtraDataList.h>
#include <ExtraData/ExtraCharge.h>
#include <ExtraData/ExtraCount.h>
#include <ExtraData/ExtraEnchantment.h>
#include <ExtraData/ExtraHealth.h>
#include <ExtraData/ExtraPoison.h>
#include <ExtraData/ExtraSoul.h>
#include <ExtraData/ExtraTextDisplayData.h>
#include <ExtraData/ExtraWorn.h>
#include <ExtraData/ExtraWornLeft.h>
#include <Forms/EnchantmentItem.h>
#include <Forms/AlchemyItem.h>
#include <EquipManager.h>
#include <DefaultObjectManager.h>
#include <BSAnimationGraphManager.h>
#include <Havok/BShkbAnimationGraph.h>
#include <Havok/hkbBehaviorGraph.h>
#include <Havok/hkbVariableValueSet.h>
#include <Havok/hkbStateMachine.h>
#include <Forms/TESObjectCELL.h>
#include <Forms/TESWorldSpace.h>
#include <Forms/TESActorBase.h>

#include <Structs/AnimationGraphDescriptorManager.h>
#include <Structs/AnimationVariables.h>
#include <ActorNativeGuard.h>
#include <InventoryTransferReconcile.h>
#include <Messages/InventoryTransfer.h>
#include <atomic>
#include <cmath>
#include <limits>
#include <vector>

namespace
{
std::atomic<uint64_t> s_nextTransferCorrId{1};
thread_local uint64_t t_activeTransferCorrId{0};

struct ActivePairedTransferCapture
{
    uint32_t SourceFormId{};
    uint32_t DestFormId{};
    uint32_t ItemFormId{};
    GameId BaseId{};
    bool HasOuterExtra{};
    bool SuppressedNestedAdd{};
    // ADR17-F4: tracks distinct nested AddObjectToContainer stack buckets so mixed-extra
    // batch transfers (apExtraList == nullptr, aCount > 1) never collapse heterogeneous stacks.
    std::vector<Inventory::Entry> NestedBuckets{};
};

thread_local ActivePairedTransferCapture* t_activePairedTransfer{nullptr};

struct ScopedPairedTransferSuppression
{
    ActivePairedTransferCapture State{};
    ActivePairedTransferCapture* Previous{nullptr};
    bool Active{false};

    ScopedPairedTransferSuppression(bool aEnabled, uint32_t aSrcFormId, uint32_t aDstFormId, uint32_t aItemFormId,
                                    GameId aBaseId, bool aHasOuterExtra) noexcept
        : Previous(t_activePairedTransfer)
        , Active(aEnabled)
    {
        if (Active)
        {
            State.SourceFormId = aSrcFormId;
            State.DestFormId = aDstFormId;
            State.ItemFormId = aItemFormId;
            State.BaseId = aBaseId;
            State.HasOuterExtra = aHasOuterExtra;
            t_activePairedTransfer = &State;
        }
    }

    ~ScopedPairedTransferSuppression() noexcept
    {
        if (Active)
            t_activePairedTransfer = Previous;
    }
};

bool IsStackEligibleForPairedTransfer(const Inventory::Entry& acEntry) noexcept
{
    if (!acEntry.BaseId || acEntry.IsQuestItem || acEntry.IsWorn())
        return false;
    if (acEntry.EnchantData.Effects.size() > InventoryTransfer::kMaxStackEffects)
        return false;
    if (!std::isfinite(acEntry.ExtraCharge) || !std::isfinite(acEntry.ExtraHealth))
        return false;
    for (const auto& effect : acEntry.EnchantData.Effects)
    {
        if (!std::isfinite(effect.Magnitude) || !std::isfinite(effect.RawCost))
            return false;
    }
    return true;
}

struct ScopedTransferCorrId
{
    uint64_t Previous{0};
    uint64_t Current{0};
    bool Active{false};

    explicit ScopedTransferCorrId(const bool aEnabled) noexcept
        : Previous(t_activeTransferCorrId)
        , Current(aEnabled ? s_nextTransferCorrId.fetch_add(1, std::memory_order_relaxed) : 0)
        , Active(aEnabled)
    {
        if (Active)
            t_activeTransferCorrId = Current;
    }

    ~ScopedTransferCorrId() noexcept
    {
        if (Active)
            t_activeTransferCorrId = Previous;
    }
};
} // namespace

uint64_t TESObjectREFR::GetActiveInventoryTransferCorrelationId() noexcept
{
    return t_activeTransferCorrId;
}

bool TESObjectREFR::TrySuppressNestedInventoryAdd(
    uint32_t aDstFormId, uint32_t aOldOwnerFormId, uint32_t aItemFormId, ExtraDataList* apExtraData, int32_t aCount) noexcept
{
    auto* pActive = t_activePairedTransfer;
    if (!pActive || aCount <= 0)
        return false;
    if (pActive->DestFormId != aDstFormId || pActive->ItemFormId != aItemFormId)
        return false;
    if (aOldOwnerFormId != 0 && aOldOwnerFormId != pActive->SourceFormId)
        return false;

    pActive->SuppressedNestedAdd = true;
    if (!pActive->HasOuterExtra)
    {
        Inventory::Entry observed{};
        observed.BaseId = pActive->BaseId;
        observed.Count = aCount;
        if (apExtraData)
        {
            ScopedExtraDataOverride _;
            TESObjectREFR::GetItemFromExtraData(observed, apExtraData);
            observed.Count = aCount;
        }
        InventoryTransferReconcile::RecordNestedTransferBucket(pActive->NestedBuckets, observed);
    }
    return true;
}

extern const AnimationGraphDescriptor* BehaviorVarPatch(BSAnimationGraphManager* pManager, Actor* pActor);

namespace
{
void QueueReferenceInventoryChange(InventoryMutation::Tracker::Capture& aCapture, TESObjectREFR* apReference, InventoryChangeEvent aEvent, TESObjectREFR* apTransferReference)
{
    auto& runner = World::Get().GetRunner();
    const uint64_t cSession = runner.CaptureSession();
    if (const auto* pActor = Cast<Actor>(apReference))
    {
        Utils::ReportUpdateThreadCheck(Utils::UpdateThreadCheckSite::ActorInventory);
        auto ownershipToken = Utils::GetLocalOwnershipToken(pActor->formID);
        if (!ownershipToken && apTransferReference == PlayerCharacter::Get())
            ownershipToken = Utils::GetRemoteOwnershipToken(pActor->formID);

        if (!ownershipToken)
        {
            // Not captured, but the native edit must still not overlap an inventory replacement of this actor.
            InventoryMutation::g_tracker.AwaitFence(aCapture, pActor->formID);
            return;
        }

        aEvent.ServerId = ownershipToken->ServerId;
        aEvent.OwnershipEpoch = ownershipToken->OwnershipEpoch;
    }

    InventoryMutation::Queue(aCapture, runner, cSession, std::move(aEvent));
}

// Descriptor indices are only valid for the behavior project they came from, and the same Actor can switch projects
// (e.g. Respawn() re-rolling a leveled hare into a fox), so recompute the descriptor whenever the project changes.
void UpdateGraphDescriptorHash(Actor* apActor, BSAnimationGraphManager* apManager, int aForceIndex) noexcept
{
    auto* pExtension = apActor->GetExtension();
    const auto cProjectKey = apManager->GetProjectKey(aForceIndex);
    if (pExtension->GraphDescriptorHash != 0 && pExtension->GraphDescriptorProjectKey == cProjectKey)
        return;

    const auto cPreviousHash = pExtension->GraphDescriptorHash;
    pExtension->GraphDescriptorHash = apManager->GetDescriptorKey(aForceIndex);
    pExtension->GraphDescriptorProjectKey = cProjectKey;

    if (cPreviousHash != 0)
        spdlog::info("Animation graph project of actor {:X} changed, graph descriptor {} -> {}", apActor->formID, cPreviousHash, pExtension->GraphDescriptorHash);
}
}

TP_THIS_FUNCTION(TActivate, bool, TESObjectREFR, TESObjectREFR* apActivator, uint8_t aUnk1, TESBoundObject* apObjectToGet, int32_t aCount, char aDefaultProcessing);
TP_THIS_FUNCTION(TAddInventoryItem, void, TESObjectREFR, TESBoundObject* apItem, ExtraDataList* apExtraData, int32_t aCount, TESObjectREFR* apOldOwner);
TP_THIS_FUNCTION(
    TRemoveInventoryItem, BSPointerHandle<TESObjectREFR>*, TESObjectREFR, BSPointerHandle<TESObjectREFR>* apResult, TESBoundObject* apItem, int32_t aCount, ITEM_REMOVE_REASON aReason, ExtraDataList* apExtraList, TESObjectREFR* apMoveToRef, const NiPoint3* apDropLoc, const NiPoint3* apRotate);
TP_THIS_FUNCTION(TPlayAnimationAndWait, bool, void, uint32_t auiStackID, TESObjectREFR* apSelf, BSFixedString* apAnimation, BSFixedString* apEventName);
TP_THIS_FUNCTION(TPlayAnimation, bool, void, uint32_t auiStackID, TESObjectREFR* apSelf, BSFixedString* apEventName);
TP_THIS_FUNCTION(TRotate, void, TESObjectREFR, float aAngle);
TP_THIS_FUNCTION(TLockChange, void, TESObjectREFR);
TP_THIS_FUNCTION(TSetLeveledCreature, void, TESObjectREFR, TESActorBase* apOriginalBase, TESActorBase* apTemplateBase);

static TActivate* RealActivate = nullptr;
static TAddInventoryItem* RealAddInventoryItem = nullptr;
static TRemoveInventoryItem* RealRemoveInventoryItem = nullptr;
static TPlayAnimationAndWait* RealPlayAnimationAndWait = nullptr;
static TPlayAnimation* RealPlayAnimation = nullptr;
static TRotate* RealRotateX = nullptr;
static TRotate* RealRotateY = nullptr;
static TRotate* RealRotateZ = nullptr;
static TLockChange* RealLockChange = nullptr;
static TSetLeveledCreature* RealSetLeveledCreature = nullptr;

#ifdef SAVE_STUFF

#include <Games/Skyrim/SaveLoad.h>

void TESObjectREFR::Save_Reversed(const uint32_t aChangeFlags, Buffer::Writer& aWriter)
{
    TESForm::Save_Reversed(aChangeFlags, aWriter);

    if (aChangeFlags & CHANGE_REFR_BASEOBJECT)
    {
        // save baseForm->formID;
        // we don't because each player has it's own form id system
    }

    if (aChangeFlags & CHANGE_REFR_SCALE)
    {
        // So skyrim does some weird conversion shit here, we are going to do the same for now
        float fScale = scale;
        fScale /= 100.f;
        aWriter.WriteBytes((uint8_t*)&fScale, 4);
    }

    // So skyrim
    uint32_t extraFlags = 0xA6021C40;
    if (formType == Character)
        extraFlags = 0xA6061840;

    if (aChangeFlags & extraFlags)
    {
        // We have flags to save
    }

    if (aChangeFlags & (CHANGE_REFR_INVENTORY | CHANGE_REFR_LEVELED_INVENTORY))
    {
    }

    if (aChangeFlags & CHANGE_REFR_ANIMATION)
    {
        // do something with animations
        // get extradata 0x41
    }
}

#endif

TESObjectREFR* TESObjectREFR::GetByHandle(uint32_t aHandle) noexcept
{
    TESObjectREFR* pResult = nullptr;

    using TGetRefrByHandle = void(uint32_t & aHandle, TESObjectREFR * &apResult);

    POINTER_SKYRIMSE(TGetRefrByHandle, s_getRefrByHandle, 17201);

    s_getRefrByHandle.Get()(aHandle, pResult);

    if (pResult)
        pResult->handleRefObject.DecRefHandle();

    return pResult;
}

BSPointerHandle<TESObjectREFR> TESObjectREFR::GetHandle() const noexcept
{
    TP_THIS_FUNCTION(TGetHandle, BSPointerHandle<TESObjectREFR>, const TESObjectREFR, BSPointerHandle<TESObjectREFR>* apResult);
    POINTER_SKYRIMSE(TGetHandle, s_getHandle, 19846);

    BSPointerHandle<TESObjectREFR> result{};
    TiltedPhoques::ThisCall(s_getHandle, this, &result);

    return result;
}

uint32_t* TESObjectREFR::GetNullHandle() noexcept
{
    POINTER_SKYRIMSE(uint32_t, s_nullHandle, 400312);

    return s_nullHandle.Get();
}

void TESObjectREFR::SetRotation(float aX, float aY, float aZ) noexcept
{
    TiltedPhoques::ThisCall(RealRotateX, this, aX);
    TiltedPhoques::ThisCall(RealRotateY, this, aY);
    TiltedPhoques::ThisCall(RealRotateZ, this, aZ);
}

void TESObjectREFR::SetLeveledCreature(TESActorBase* apOriginalBase, TESActorBase* apTemplateA) noexcept
{
    TP_THIS_FUNCTION(TSetLeveledCreature, void, TESObjectREFR, TESActorBase*, TESActorBase*);
    POINTER_SKYRIMSE(TSetLeveledCreature, s_SetLeveledCreature, 20231);
    TiltedPhoques::ThisCall(s_SetLeveledCreature, this, apOriginalBase, apTemplateA);
}

using TiltedPhoques::Serialization;

void TESObjectREFR::SaveAnimationVariables(AnimationVariables& aVariables) const noexcept
{
    const auto spManager = animationGraphHolder.GetAnimationGraphManagerPtr();
    if (spManager)
    {
        BSAnimationGraphManager* pManager = spManager.get();
        BSSpinLockGuard _{pManager->lock};

        if (pManager->animationGraphIndex < pManager->animationGraphs.size)
        {
            auto* pActor = Cast<Actor>(this);
            if (!pActor)
                return;

            const BShkbAnimationGraph* pGraph = nullptr;

            if (pActor->formID == 0x14)
                pGraph = pManager->animationGraphs.Get(0);
            else
                pGraph = pManager->animationGraphs.Get(pManager->animationGraphIndex);

            if (!pGraph)
                return;

            if (!pGraph->behaviorGraph || !pGraph->behaviorGraph->stateMachine || !pGraph->behaviorGraph->stateMachine->name)
                return;

            // Force third person graph to be used on player
            UpdateGraphDescriptorHash(pActor, pManager, pActor->formID == 0x14 ? 0 : -1);
            auto* pExtendedActor = pActor->GetExtension();

            auto pDescriptor = AnimationGraphDescriptorManager::Get().GetDescriptor(pExtendedActor->GraphDescriptorHash);

            // Modded behavior check if descriptor wasn't found
            if (!pDescriptor)
                pDescriptor = BehaviorVarPatch(pManager, pActor);

            if (!pDescriptor)
                return;

            const auto* pVariableSet = pGraph->behaviorGraph->animationVariables;

            if (!pVariableSet)
                return;

            aVariables.Booleans.assign(pDescriptor->BooleanLookUpTable.size(), false);
            aVariables.Floats.assign(pDescriptor->FloatLookupTable.size(), 0.f);
            aVariables.Integers.assign(pDescriptor->IntegerLookupTable.size(), 0);

            for (size_t i = 0; i < pDescriptor->BooleanLookUpTable.size(); ++i)
            {
                const auto idx = pDescriptor->BooleanLookUpTable[i];

                if (pVariableSet->size > idx && pVariableSet->data[idx] != 0)
                    aVariables.Booleans[i] = true;
            }

            for (size_t i = 0; i < pDescriptor->FloatLookupTable.size(); ++i)
            {
                const auto idx = pDescriptor->FloatLookupTable[i];

                if (pVariableSet->size > idx)
                    aVariables.Floats[i] = *reinterpret_cast<float*>(&pVariableSet->data[idx]);
            }

            for (size_t i = 0; i < pDescriptor->IntegerLookupTable.size(); ++i)
            {
                const auto idx = pDescriptor->IntegerLookupTable[i];

                if (pVariableSet->size > idx)
                    aVariables.Integers[i] = *reinterpret_cast<uint32_t*>(&pVariableSet->data[idx]);
            }
        }
    }
}

void TESObjectREFR::LoadAnimationVariables(const AnimationVariables& aVariables) const noexcept
{
    const auto spManager = animationGraphHolder.GetAnimationGraphManagerPtr();
    if (spManager)
    {
        BSAnimationGraphManager* pManager = spManager.get();
        BSSpinLockGuard _{pManager->lock};

        if (pManager->animationGraphIndex < pManager->animationGraphs.size)
        {
            const auto* pGraph = pManager->animationGraphs.Get(pManager->animationGraphIndex);

            if (!pGraph)
                return;

            if (!pGraph->behaviorGraph || !pGraph->behaviorGraph->stateMachine || !pGraph->behaviorGraph->stateMachine->name)
                return;

            auto* pActor = Cast<Actor>(this);
            if (!pActor)
                return;

            UpdateGraphDescriptorHash(pActor, pManager, -1);
            auto* pExtendedActor = pActor->GetExtension();

            auto pDescriptor = AnimationGraphDescriptorManager::Get().GetDescriptor(pExtendedActor->GraphDescriptorHash);

            // Modded behavior check if descriptor wasn't found
            if (!pDescriptor)
                pDescriptor = BehaviorVarPatch(pManager, pActor);

            if (!pDescriptor)
                return;

            const auto* pBehaviorGraph = pGraph->behaviorGraph;
            const auto* pVariableSet = pBehaviorGraph->animationVariables;

            if (!pVariableSet)
                return;

            // Never write into a variable whose word is an index: a wrong descriptor would turn the synced value into an
            // out-of-bounds index that Havok reads later, when it copies the variable to a bound node.
            for (size_t i = 0; i < pDescriptor->BooleanLookUpTable.size(); ++i)
            {
                const auto idx = pDescriptor->BooleanLookUpTable[i];

                if (pVariableSet->size > idx && pBehaviorGraph->IsWordVariable(idx))
                {
                    pVariableSet->data[idx] = aVariables.Booleans.size() > i ? aVariables.Booleans[i] : false;
                }
            }

            for (size_t i = 0; i < pDescriptor->FloatLookupTable.size(); ++i)
            {
                const auto idx = pDescriptor->FloatLookupTable[i];

                if (pVariableSet->size > idx && pBehaviorGraph->IsWordVariable(idx))
                {
                    *reinterpret_cast<float*>(&pVariableSet->data[idx]) = aVariables.Floats.size() > i ? aVariables.Floats[i] : 0.f;
                }
            }

            for (size_t i = 0; i < pDescriptor->IntegerLookupTable.size(); ++i)
            {
                const auto idx = pDescriptor->IntegerLookupTable[i];

                if (pVariableSet->size > idx && pBehaviorGraph->IsWordVariable(idx))
                {
                    *reinterpret_cast<uint32_t*>(&pVariableSet->data[idx]) = aVariables.Integers.size() > i ? aVariables.Integers[i] : 0;
                }
            }
        }
    }
}

uint32_t TESObjectREFR::GetCellId() const noexcept
{
    if (!parentCell)
        return 0;

    const auto* pWorldSpace = parentCell->worldspace;

    return pWorldSpace != nullptr ? pWorldSpace->formID : parentCell->formID;
}

TESWorldSpace* TESObjectREFR::GetWorldSpace() const noexcept
{
    auto* pParentCell = GetParentCellEx();
    if (pParentCell && !(pParentCell->cellFlags & 1))
        return pParentCell->worldspace;

    return nullptr;
}

ExtraDataList* TESObjectREFR::GetExtraDataList() noexcept
{
    return &extraData;
}

// Delete() should only be used on temporaries
void TESObjectREFR::Delete() const noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(void, ObjectReference, Delete);

    s_pDelete(this);
}

void TESObjectREFR::Disable() const noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(void, ObjectReference, Disable, bool);

    s_pDisable(this, true);
}

void TESObjectREFR::Enable() const noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(void, ObjectReference, Enable, bool);

    s_pEnable(this, true);
}

// Skyrim: MoveTo() can fail, causing the object to be deleted
extern thread_local bool g_forceAnimation;

void TESObjectREFR::MoveTo(TESObjectCELL* apCell, const NiPoint3& acPosition) const noexcept
{
    // Verified 1.7.104.0 TESObjectCELL::IncQueuedRefCount (ID 19151, VA 0x1402c9740) dereferences
    // loadedCellData (+0x130) + 0x170 without a null check when IOManager queues 3D (#69).
    if (!ActorNativeGuard::CanMoveActorToCell(formID == 0x14, apCell != nullptr, apCell && apCell->loadedCellData != nullptr))
    {
        spdlog::warn("TESObjectREFR::MoveTo: skipped move for {:X} because target cell {:X} is null or unloaded (#69)", formID, apCell ? apCell->formID : 0u);
        return;
    }

    ScopedReferencesOverride recursionGuard;

    // 1.7.104.0 InternalMoveTo (ID 56626) -> ForceState (ID 37313) -> Actor::ExitFurniture (ID 38697)
    // dispatches furniture-exit TESActionData through ActorMediator::PerformAction (ID 38949).
    // Scope g_forceAnimation ONLY for remote actors so HookPerformAction allows the exit animation
    // without suppressing upstream actions on local actors (e.g. PlayerCharacter::RespawnPlayer).
    const bool cPrevForceAnimation = g_forceAnimation;
    if (formType == Actor::Type)
    {
        const auto* pActor = static_cast<const Actor*>(this);
        if (const auto* pExt = const_cast<Actor*>(pActor)->GetExtension(); pExt && pExt->IsRemote())
            g_forceAnimation = true;
    }

    TP_THIS_FUNCTION(TInternalMoveTo, bool, const TESObjectREFR, uint32_t*&, TESObjectCELL*, TESWorldSpace*, const NiPoint3&, const NiPoint3&);

    POINTER_SKYRIMSE(TInternalMoveTo, s_internalMoveTo, 56626);

    TiltedPhoques::ThisCall(s_internalMoveTo, this, GetNullHandle(), apCell, apCell->worldspace, acPosition, rotation);

    g_forceAnimation = cPrevForceAnimation;
}

void TESObjectREFR::PayGold(int32_t aAmount) noexcept
{
    ScopedInventoryOverride _;
    PayGoldToContainer(nullptr, aAmount);
}

void TESObjectREFR::PayGoldToContainer(TESObjectREFR* pContainer, int32_t aAmount) noexcept
{
    TP_THIS_FUNCTION(TPayGoldToContainer, void, TESObjectREFR, TESObjectREFR*, int32_t);
    POINTER_SKYRIMSE(TPayGoldToContainer, s_payGoldToContainer, 37511);
    TiltedPhoques::ThisCall(s_payGoldToContainer, this, pContainer, aAmount);
}

Lock* TESObjectREFR::GetLock() const noexcept
{
    TP_THIS_FUNCTION(TGetLock, Lock*, const TESObjectREFR);
    POINTER_SKYRIMSE(TGetLock, realGetLock, 20223);

    return TiltedPhoques::ThisCall(realGetLock, this);
}

Lock* TESObjectREFR::CreateLock() noexcept
{
    TP_THIS_FUNCTION(TCreateLock, Lock*, TESObjectREFR);
    POINTER_SKYRIMSE(TCreateLock, realCreateLock, 20221);

    return TiltedPhoques::ThisCall(realCreateLock, this);
}

void TESObjectREFR::LockChange() noexcept
{
    TiltedPhoques::ThisCall(RealLockChange, this);
}

const float TESObjectREFR::GetHeight() noexcept
{
    auto boundMax = GetBoundMax();
    return boundMax.z - GetBoundMin().z;
}

TESObjectREFR::OpenState TESObjectREFR::GetOpenState() noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(TESObjectREFR::OpenState, ObjectReference, GetOpenState);

    return s_pGetOpenState(this);
}

int32_t TESObjectREFR::GetCurrentDestructionStage() noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(int32_t, ObjectReference, GetCurrentDestructionStage);

    return s_pGetCurrentDestructionStage(this);
}

ExtraContainerChanges::Data* TESObjectREFR::GetContainerChanges() const noexcept
{
    TP_THIS_FUNCTION(TGetContainterChanges, ExtraContainerChanges::Data*, const TESObjectREFR);

    POINTER_SKYRIMSE(TGetContainterChanges, s_getContainerChangs, 16040);

    return TiltedPhoques::ThisCall(s_getContainerChangs, this);
}

void TESObjectREFR::RemoveAllItems() noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(void, ObjectReference, RemoveAllItems, TESObjectREFR*, bool, bool);

    ScopedEquipOverride equipOverride;

    s_pRemoveAllItems(this, nullptr, false, true);
}

TESContainer* TESObjectREFR::GetContainer() const noexcept
{
    TP_THIS_FUNCTION(TGetContainer, TESContainer*, const TESObjectREFR);

    POINTER_SKYRIMSE(TGetContainer, s_getContainer, 19702);

    return TiltedPhoques::ThisCall(s_getContainer, this);
}

int64_t TESObjectREFR::GetItemCountInInventory(TESForm* apItem) const noexcept
{
    int64_t count = GetContainer()->GetItemCount(apItem);

    auto* pContainerChanges = GetContainerChanges()->entries;
    for (auto pChange : *pContainerChanges)
    {
        if (pChange && pChange->form)
        {
            if (pChange->form->formID == apItem->formID)
            {
                count += pChange->count;
                break;
            }
        }
    }

    return count;
}

int64_t TESObjectREFR::SafeGetItemCountInInventory(TESForm* apItem) const noexcept
{
    if (!apItem)
        return 0;

    int64_t count = 0;
    // Pure read-only base container scan (matches 1.7.104.0 ID 14529 without mutating state).
    if (const auto* pContainer = GetContainer(); pContainer && pContainer->entries)
    {
        for (uint32_t i = 0; i < pContainer->count; ++i)
        {
            const auto* pEntry = pContainer->entries[i];
            if (pEntry && pEntry->form && pEntry->form->formID == apItem->formID)
                count += static_cast<int64_t>(pEntry->count);
        }
    }

    // Pure read-only BSReadLock lookup (never calls mutating GetContainerChanges ID 16040).
    if (const auto* pExtra = static_cast<const ExtraContainerChanges*>(extraData.GetByType(ExtraDataType::ContainerChanges));
        pExtra && pExtra->data && pExtra->data->entries)
    {
        for (const auto* pChange : *pExtra->data->entries)
        {
            if (pChange && pChange->form && pChange->form->formID == apItem->formID)
            {
                count += static_cast<int64_t>(pChange->count);
                break;
            }
        }
    }

    return count;
}

TESObjectCELL* TESObjectREFR::GetParentCellEx() const noexcept
{
    return parentCell ? parentCell : GetSaveParentCell();
}

void TESObjectREFR::GetItemFromExtraData(Inventory::Entry& arEntry, ExtraDataList* apExtraDataList) noexcept
{
    if (!apExtraDataList)
        return;

    auto& modSystem = World::Get().GetModSystem();

    if (ExtraCount* pExtraCount = Cast<ExtraCount>(apExtraDataList->GetByType(ExtraDataType::Count)))
    {
        arEntry.Count = pExtraCount->count;
    }

    if (ExtraCharge* pExtraCharge = Cast<ExtraCharge>(apExtraDataList->GetByType(ExtraDataType::Charge)))
    {
        arEntry.ExtraCharge = pExtraCharge->fCharge;
    }

    if (ExtraEnchantment* pExtraEnchantment = Cast<ExtraEnchantment>(apExtraDataList->GetByType(ExtraDataType::Enchantment)))
    {
        if (!pExtraEnchantment->pEnchantment)
        {
            spdlog::warn("{}: null enchantment in ExtraEnchantment", __FUNCTION__);
        }
        else
        {
            modSystem.GetServerModId(pExtraEnchantment->pEnchantment->formID, arEntry.ExtraEnchantId);

        if (pExtraEnchantment->pEnchantment->formID & 0xFF000000)
        {
            for (EffectItem* pEffectItem : pExtraEnchantment->pEnchantment->listOfEffects)
            {
                TP_ASSERT(pEffectItem, "pEffectItem is null.");
                if (!pEffectItem || !pEffectItem->pEffectSetting)
                    continue;

                Inventory::EffectItem effect;
                effect.Magnitude = pEffectItem->data.fMagnitude;
                effect.Area = pEffectItem->data.iArea;
                effect.Duration = pEffectItem->data.iDuration;
                effect.RawCost = pEffectItem->fRawCost;
                modSystem.GetServerModId(pEffectItem->pEffectSetting->formID, effect.EffectId);
                arEntry.EnchantData.Effects.push_back(effect);
            }

            uint32_t objectId = modSystem.GetGameId(arEntry.BaseId);
            TESForm* pObject = TESForm::GetById(objectId);
            if (pObject)
                arEntry.EnchantData.IsWeapon = pObject->formType == FormType::Weapon;
        }
        }

        arEntry.ExtraEnchantCharge = pExtraEnchantment->usCharge;
        arEntry.ExtraEnchantRemoveUnequip = pExtraEnchantment->bRemoveOnUnequip;
    }

    if (ExtraHealth* pExtraHealth = Cast<ExtraHealth>(apExtraDataList->GetByType(ExtraDataType::Health)))
    {
        arEntry.ExtraHealth = pExtraHealth->fHealth;
    }

    if (ExtraPoison* pExtraPoison = Cast<ExtraPoison>(apExtraDataList->GetByType(ExtraDataType::Poison)))
    {
        TP_ASSERT(pExtraPoison->pPoison, "Null poison in ExtraPoison");
        if (pExtraPoison && pExtraPoison->pPoison)
        {
            modSystem.GetServerModId(pExtraPoison->pPoison->formID, arEntry.ExtraPoisonId);
            arEntry.ExtraPoisonCount = pExtraPoison->uiCount;
        }
    }

    if (ExtraSoul* pExtraSoul = Cast<ExtraSoul>(apExtraDataList->GetByType(ExtraDataType::Soul)))
    {
        arEntry.ExtraSoulLevel = (int32_t)pExtraSoul->cSoul;
    }

    /*
    if (ExtraTextDisplayData* pExtraTextDisplayData = Cast<ExtraTextDisplayData>(apExtraDataList->GetByType(ExtraDataType::TextDisplayData)))
    {
        if (pExtraTextDisplayData->DisplayName)
            arEntry.ExtraTextDisplayName = pExtraTextDisplayData->DisplayName;
        else
            arEntry.ExtraTextDisplayName = "";
    }
    */

    arEntry.ExtraWorn = apExtraDataList->Contains(ExtraDataType::Worn);
    arEntry.ExtraWornLeft = apExtraDataList->Contains(ExtraDataType::WornLeft);

    arEntry.IsQuestItem = apExtraDataList->HasQuestObjectAlias();
}

ExtraDataList* TESObjectREFR::GetExtraDataFromItem(const Inventory::Entry& arEntry) noexcept
{
    auto& modSystem = World::Get().GetModSystem();

    ExtraDataList* pExtraDataList = nullptr;

    if (!arEntry.ContainsExtraData())
        return pExtraDataList;

    pExtraDataList = ExtraDataList::New();

    if (arEntry.ExtraCharge > 0.f)
    {
        pExtraDataList->SetChargeData(arEntry.ExtraCharge);
    }

    if (arEntry.ExtraEnchantId != 0)
    {
        EnchantmentItem* pEnchantment = nullptr;
        if (arEntry.ExtraEnchantId.ModId == 0xFFFFFFFF)
        {
            pEnchantment = EnchantmentItem::Create(arEntry.EnchantData);
        }
        else
        {
            uint32_t enchantId = modSystem.GetGameId(arEntry.ExtraEnchantId);
            pEnchantment = Cast<EnchantmentItem>(TESForm::GetById(enchantId));
        }

        // Null when the enchantment (or all of a created one's effects) comes from a mod this client doesn't have.
        // Attaching a null enchantment crashes later when the item is equipped or shown, so sync the item without it.
        if (pEnchantment)
            pExtraDataList->SetEnchantmentData(pEnchantment, arEntry.ExtraEnchantCharge, arEntry.ExtraEnchantRemoveUnequip);
        else
            spdlog::warn(
                "Item {:X}:{:X}: skipping enchantment {:X}:{:X}, not available on this client (missing mod?)", arEntry.BaseId.ModId, arEntry.BaseId.BaseId,
                arEntry.ExtraEnchantId.ModId, arEntry.ExtraEnchantId.BaseId);
    }

    if (arEntry.ExtraPoisonId != 0)
    {
        // TODO: does poison have the same temp problem as enchants?
        // doesn't seem to be the case, there are only like 3 poisons, and no custom ones
        TP_ASSERT(arEntry.ExtraPoisonId.ModId != 0xFFFFFFFF, "Poison is sent as temp!");

        uint32_t poisonId = modSystem.GetGameId(arEntry.ExtraPoisonId);
        if (AlchemyItem* pPoison = Cast<AlchemyItem>(TESForm::GetById(poisonId)))
        {
            pExtraDataList->SetPoison(pPoison, arEntry.ExtraPoisonCount);
        }
    }

    if (arEntry.ExtraHealth > 0.f)
    {
        pExtraDataList->SetHealth(arEntry.ExtraHealth);
    }

    if (arEntry.ExtraSoulLevel > 0 && arEntry.ExtraSoulLevel <= 5)
    {
        pExtraDataList->SetSoulData(static_cast<SOUL_LEVEL>(arEntry.ExtraSoulLevel));
    }

    if (arEntry.ExtraWorn)
    {
        pExtraDataList->SetWorn(false);
    }

    if (arEntry.ExtraWornLeft)
    {
        pExtraDataList->SetWorn(true);
    }

    // TODO: this is causing crashes
    /*
    if (!arEntry.ExtraTextDisplayName.empty())
    {
        ExtraTextDisplayData* pExtraText = Memory::Allocate<ExtraTextDisplayData>();
        *((uint64_t*)pExtraText) = 0x1416244D0;
        pExtraText->next = nullptr;
        pExtraText->DisplayName = arEntry.ExtraTextDisplayName.c_str();
        pExtraText->usCustomNameLength = arEntry.ExtraTextDisplayName.length();
        pExtraText->iOwnerInstance = -2;
        pExtraText->fTemperFactor = 1.0F;
        pExtraDataList->Add(ExtraDataType::TextDisplayData, pExtraText);
    }
    */

    if (pExtraDataList->data == nullptr)
    {
        Memory::Delete(pExtraDataList->bitfield);
        Memory::Delete(pExtraDataList);
        pExtraDataList = nullptr;
    }

    return pExtraDataList;
}

Inventory TESObjectREFR::GetInventory() const noexcept
{
    return GetInventory([](TESForm& aForm) { return true; });
}

Inventory TESObjectREFR::GetInventory(std::function<bool(TESForm&)> aFilter) const noexcept
{
    auto& modSystem = World::Get().GetModSystem();
    Inventory inventory{};

    if (TESContainer* pBaseContainer = GetContainer())
    {
        for (int i = 0; i < pBaseContainer->count; i++)
        {
            TESContainer::Entry* pGameEntry = pBaseContainer->entries[i];
            if (!pGameEntry || !pGameEntry->form)
            {
                spdlog::warn("Entry or form for inventory item is null.");
                continue;
            }

            if (!aFilter(*pGameEntry->form))
                continue;

            Inventory::Entry entry;
            modSystem.GetServerModId(pGameEntry->form->formID, entry.BaseId);
            entry.Count = pGameEntry->count;

            inventory.Entries.push_back(std::move(entry));
        }
    }

    Inventory extraInventory{};

    auto pExtraContChangesEntries = GetContainerChanges()->entries;
    for (auto pGameEntry : *pExtraContChangesEntries)
    {
        if (!pGameEntry)
            continue;

        if (!aFilter(*pGameEntry->form))
            continue;

        Inventory::Entry entry{};
        modSystem.GetServerModId(pGameEntry->form->formID, entry.BaseId);
        entry.Count = pGameEntry->count;

        for (ExtraDataList* pExtraDataList : *pGameEntry->dataList)
        {
            if (!pExtraDataList)
                continue;

            Inventory::Entry innerEntry;
            innerEntry.BaseId = entry.BaseId;
            innerEntry.Count = 1;

            GetItemFromExtraData(innerEntry, pExtraDataList);

            entry.Count -= innerEntry.Count;

            extraInventory.Entries.push_back(std::move(innerEntry));
        }

        if (entry.Count != 0)
            extraInventory.Entries.push_back(std::move(entry));
    }

    spdlog::debug("ExtraInventory count: {}", extraInventory.Entries.size());

    Inventory minimizedExtraInventory{};

    for (auto& entry : extraInventory.Entries)
    {
        auto duplicate = std::find_if(minimizedExtraInventory.Entries.begin(), minimizedExtraInventory.Entries.end(), [entry](const Inventory::Entry& newEntry) { return newEntry.CanBeMerged(entry); });

        if (duplicate == std::end(minimizedExtraInventory.Entries))
        {
            minimizedExtraInventory.Entries.push_back(entry);
            continue;
        }

        duplicate->Count += entry.Count;
    }

    spdlog::debug("MinExtraInventory count: {}", minimizedExtraInventory.Entries.size());

    for (auto& entry : minimizedExtraInventory.Entries)
    {
        if (entry.ContainsExtraData())
            continue;

        auto duplicate = std::find_if(inventory.Entries.begin(), inventory.Entries.end(), [entry](const Inventory::Entry& newEntry) { return newEntry.CanBeMerged(entry); });

        if (duplicate == std::end(inventory.Entries))
            continue;

        entry.Count += duplicate->Count;
        duplicate->Count = 0;
    }

    spdlog::debug("MinExtraInventory count after: {}", minimizedExtraInventory.Entries.size());

    inventory.Entries.insert(inventory.Entries.end(), minimizedExtraInventory.Entries.begin(), minimizedExtraInventory.Entries.end());

    spdlog::debug("Inventory count before: {}", inventory.Entries.size());

    inventory.RemoveByFilter([](const auto& entry) { return entry.Count == 0; });

    spdlog::debug("Inventory count after: {}", inventory.Entries.size());

    return inventory;
}

Inventory TESObjectREFR::GetArmor() const noexcept
{
    return GetInventory([](TESForm& aForm) { return aForm.formType == FormType::Armor; });
}

Inventory TESObjectREFR::GetWornArmor() const noexcept
{
    Inventory wornArmor = GetArmor();
    wornArmor.RemoveByFilter([](const auto& entry) { return !entry.IsWorn(); });
    return wornArmor;
}

bool TESObjectREFR::IsItemInInventory(uint32_t aFormID) const noexcept
{
    Inventory inventory = GetInventory([aFormID](TESForm& aForm) { return aForm.formID == aFormID; });
    return !inventory.Entries.empty();
}

void TESObjectREFR::SetInventory(const Inventory& aInventory) noexcept
{
    spdlog::debug("Setting inventory for {:X}", formID);

    ScopedInventoryOverride _;

    RemoveAllItems();

    for (const Inventory::Entry& entry : aInventory.Entries)
    {
        if (entry.Count != 0)
            AddOrRemoveItem(entry, true);
    }
}

Vector<uint32_t> TESObjectREFR::RemoveNonQuestItems(Inventory& aCurrentInventory) noexcept
{
    ScopedEquipOverride equipOverride_;

    Vector<uint32_t> questEntries{};

    auto& modSystem = World::Get().GetModSystem();

    for (auto& entry : aCurrentInventory.Entries)
    {
        if (entry.IsQuestItem)
        {
            uint32_t gameId = modSystem.GetGameId(entry.BaseId);
            questEntries.emplace_back(gameId);
            continue;
        }

        if (entry.Count <= 0)
            continue;

        entry.Count = -entry.Count;
        AddOrRemoveItem(entry, true);
    }

    return questEntries;
}

void TESObjectREFR::SetInventoryRetainingQuestItems(Inventory& aCurrentInventory, const Inventory& acSourceInventory) noexcept
{
    spdlog::debug("Setting inventory for {:X}", formID);

    ScopedInventoryOverride _;

    // Remove all non-quest items first
    Vector<uint32_t> questItemIds = RemoveNonQuestItems(aCurrentInventory);
    auto& modSystem = World::Get().GetModSystem();

    for (const auto& entry : acSourceInventory.Entries)
    {
        uint32_t gameId = modSystem.GetGameId(entry.BaseId);

        // If the item is not in the list of quest items, add it
        if (std::find(questItemIds.begin(), questItemIds.end(), gameId) == questItemIds.end())
        {
            if (entry.Count != 0)
                AddOrRemoveItem(entry, true);
        }
    }
}

void TESObjectREFR::AddOrRemoveItem(const Inventory::Entry& arEntry, bool aIsSettingInventory) noexcept
{
    ModSystem& modSystem = World::Get().GetModSystem();

    uint32_t objectId = modSystem.GetGameId(arEntry.BaseId);
    TESBoundObject* pObject = Cast<TESBoundObject>(TESForm::GetById(objectId));
    if (!pObject)
    {
        spdlog::warn("{}: Object to add not found, {:X}:{:X}.", __FUNCTION__, arEntry.BaseId.ModId, arEntry.BaseId.BaseId);
        return;
    }

    ExtraDataList* pExtraDataList = GetExtraDataFromItem(arEntry);

    if (arEntry.Count > 0)
    {
        bool isWorn = false;
        bool isWornLeft = false;
        if (pExtraDataList)
        {
            isWorn = pExtraDataList->Contains(ExtraDataType::Worn);
            isWornLeft = pExtraDataList->Contains(ExtraDataType::WornLeft);
        }

        spdlog::debug("Adding item {:X}, count {}", pObject->formID, arEntry.Count);
        AddObjectToContainer(pObject, pExtraDataList, arEntry.Count, nullptr);

        if (Actor* pSelfActor = Cast<Actor>(this))
        {
            if (isWorn)
                EquipManager::Get()->Equip(pSelfActor, pObject, nullptr, arEntry.Count, DefaultObjectManager::Get().rightEquipSlot, false, true, false, false);
            else if (isWornLeft)
                EquipManager::Get()->Equip(pSelfActor, pObject, nullptr, arEntry.Count, DefaultObjectManager::Get().leftEquipSlot, false, true, false, false);
        }
    }
    else if (arEntry.Count < 0)
    {
        spdlog::debug("Removing item {:X}, count {}", pObject->formID, -arEntry.Count);
        RemoveItem(pObject, -arEntry.Count, ITEM_REMOVE_REASON::kRemove, pExtraDataList, nullptr);
    }

    // TODO(cosideci): this is still flawed. Adding the refr to the quest leader is hard.
    // It is still recommended that the quest leader loots all quest items.
    if (arEntry.IsQuestItem && arEntry.Count > 0 && !aIsSettingInventory)
    {
        PlayerCharacter* pPlayer = PlayerCharacter::Get();

        if (!pPlayer->IsItemInInventory(objectId))
        {
            Actor* pActor = Cast<Actor>(this);
            if (pActor && pActor->GetExtension()->IsRemotePlayer())
                pPlayer->AddOrRemoveItem(arEntry);
        }
    }

    UpdateItemList(nullptr);
}

void TESObjectREFR::UpdateItemList(TESForm* pUnkForm) noexcept
{
    TP_THIS_FUNCTION(TUpdateItemList, void, TESObjectREFR, TESForm*);
    POINTER_SKYRIMSE(TUpdateItemList, updateItemList, 52849);
    TiltedPhoques::ThisCall(updateItemList, this, pUnkForm);
}

bool TESObjectREFR::Activate(TESObjectREFR* apActivator, uint8_t aUnk1, TESBoundObject* aObjectToGet, int32_t aCount, char aDefaultProcessing) noexcept
{
    ScopedActivateOverride _;

    return TiltedPhoques::ThisCall(RealActivate, this, apActivator, aUnk1, aObjectToGet, aCount, aDefaultProcessing);
}

void TESObjectREFR::EnableImpl() noexcept
{
    TP_THIS_FUNCTION(TEnableImpl, void, TESObjectREFR, bool aResetInventory);

    POINTER_SKYRIMSE(TEnableImpl, s_enable, 19800);

    TiltedPhoques::ThisCall(s_enable, this, false);
}

uint32_t TESObjectREFR::GetAnimationVariableInt(BSFixedString* apVariableName) noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(uint32_t, ObjectReference, GetAnimationVariableInt, BSFixedString*);

    return s_pGetAnimationVariableInt(this, apVariableName);
}

static thread_local bool s_cancelAnimationWaitEvent = false;

bool TESObjectREFR::PlayAnimationAndWait(BSFixedString* apAnimation, BSFixedString* apEventName) noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(bool, ObjectReference, PlayAnimationAndWait, BSFixedString*, BSFixedString*);

    s_cancelAnimationWaitEvent = true;
    bool result = s_pPlayAnimationAndWait(this, apAnimation, apEventName);
    s_cancelAnimationWaitEvent = false;
    return result;
}

#define OBJECT_ANIM_SYNC 0

bool TP_MAKE_THISCALL(HookPlayAnimationAndWait, void, uint32_t auiStackID, TESObjectREFR* apSelf, BSFixedString* apAnimation, BSFixedString* apEventName)
{
    spdlog::debug("Animation: {}, EventName: {}", apAnimation->AsAscii(), apEventName->AsAscii());

#if OBJECT_ANIM_SYNC
    if (!s_cancelAnimationWaitEvent && (apSelf->formID < 0xFF000000))
        World::Get().GetRunner().Trigger(ScriptAnimationEvent(apSelf->formID, apAnimation->AsAscii(), apEventName->AsAscii()));
#endif

    return TiltedPhoques::ThisCall(RealPlayAnimationAndWait, apThis, auiStackID, apSelf, apAnimation, apEventName);
}

static thread_local bool s_cancelAnimationEvent = false;

bool TESObjectREFR::PlayAnimation(BSFixedString* apEventName) noexcept
{
    using ObjectReference = TESObjectREFR;

    PAPYRUS_FUNCTION(bool, ObjectReference, PlayAnimation, BSFixedString*);

    s_cancelAnimationEvent = true;
    bool result = s_pPlayAnimation(this, apEventName);
    s_cancelAnimationEvent = false;
    return result;
}

bool TESObjectREFR::SendAnimationEvent(BSFixedString* apEventName) noexcept
{
    return animationGraphHolder.SendAnimationEvent(apEventName);
}

bool TP_MAKE_THISCALL(HookPlayAnimation, void, uint32_t auiStackID, TESObjectREFR* apSelf, BSFixedString* apEventName)
{
    spdlog::debug("EventName: {}", apEventName->AsAscii());

#if OBJECT_ANIM_SYNC
    if (!s_cancelAnimationEvent && (apSelf->formID < 0xFF000000))
        World::Get().GetRunner().Trigger(ScriptAnimationEvent(apSelf->formID, String{}, apEventName->AsAscii()));
#endif

    return TiltedPhoques::ThisCall(RealPlayAnimation, apThis, auiStackID, apSelf, apEventName);
}

bool TP_MAKE_THISCALL(HookActivate, TESObjectREFR, TESObjectREFR* apActivator, uint8_t aUnk1, TESBoundObject* apObjectToGet, int32_t aCount, char aDefaultProcessing)
{
    Actor* pActivator = Cast<Actor>(apActivator);

    // Exclude books from activation since only reading them removes them from the cell
    // Note: Books are now unsynced 
    if (pActivator && apThis->baseForm->formType != FormType::Book)
    {
        auto openState = TESObjectREFR::kNone;
        if (apThis->baseForm->formType == FormType::Door)
            openState = apThis->GetOpenState();

        World::Get().GetRunner().Trigger(
            ActivateEvent(apThis->formID, pActivator->formID, apObjectToGet ? apObjectToGet->formID : 0, aCount, aDefaultProcessing, aUnk1, openState)
        );
    }

    return TiltedPhoques::ThisCall(RealActivate, apThis, apActivator, aUnk1, apObjectToGet, aCount, aDefaultProcessing);
}

void TP_MAKE_THISCALL(HookAddInventoryItem, TESObjectREFR, TESBoundObject* apItem, ExtraDataList* apExtraData, int32_t aCount, TESObjectREFR* apOldOwner)
{
    const bool cTrace = spdlog::should_log(spdlog::level::debug) && apItem != nullptr;
    const bool cOverridden = ScopedInventoryOverride::IsOverriden();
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

        QueueReferenceInventoryChange(capture, apThis, InventoryChangeEvent(apThis->formID, std::move(item)), apOldOwner);
    }

    spdlog::debug("Adding inventory item {:X} to {:X}", apItem->formID, apThis->formID);

    TiltedPhoques::ThisCall(RealAddInventoryItem, apThis, apItem, apExtraData, aCount, apOldOwner);

    if (cTrace)
    {
        const int64_t cAfter = apThis->SafeGetItemCountInInventory(apItem);
        const uint64_t cSession = World::Get().GetRunner().CaptureSession();
        spdlog::debug(
            "inv_hook_trace hook=ref_add corr={} override={} suppressed={} session={} dst={:X} old_owner={:X} item={:X} req={} before={} after={} delta={} partial={} hp={:.2f} ench={:X}:{:X} charge={} soul={} quest={}",
            t_activeTransferCorrId, cOverridden, cSuppressedByTransfer, cSession, apThis->formID, cOldOwnerFormId,
            apItem->formID, aCount, cBefore, cAfter, cAfter - cBefore, (cAfter - cBefore) != aCount,
            tracedEntry.ExtraHealth, tracedEntry.ExtraEnchantId.ModId, tracedEntry.ExtraEnchantId.BaseId,
            tracedEntry.ExtraEnchantCharge, tracedEntry.ExtraSoulLevel, tracedEntry.IsQuestItem);
    }
}

BSPointerHandle<TESObjectREFR>*
TP_MAKE_THISCALL(HookRemoveInventoryItem, TESObjectREFR, BSPointerHandle<TESObjectREFR>* apResult, TESBoundObject* apItem, int32_t aCount, ITEM_REMOVE_REASON aReason, ExtraDataList* apExtraList, TESObjectREFR* apMoveToRef, const NiPoint3* apDropLoc, const NiPoint3* apRotate)
{
    const bool cTrace = spdlog::should_log(spdlog::level::debug) && apItem != nullptr;
    const bool cOverridden = ScopedInventoryOverride::IsOverriden();
    const uint32_t cDstFormId = apMoveToRef ? apMoveToRef->formID : 0u;

    // Determine whether this call qualifies for an ADR-0017 atomic paired transfer (Player <-> Container or Dead NPC).
    bool isPairedTransfer = false;
    bool isWithdraw = false;
    uint32_t srcServerId = 0;
    uint32_t srcEpoch = 0;
    uint32_t dstServerId = 0;
    uint32_t dstEpoch = 0;
    Inventory::Entry pairedStack{};
    const bool cHadOuterExtra = apExtraList != nullptr;

    if (!cOverridden && apItem != nullptr && aCount > 0 && apMoveToRef != nullptr && apMoveToRef != apThis &&
        World::Get().GetTransport().IsInventoryTransferEnabled())
    {
        auto* pPlayer = PlayerCharacter::Get();
        const bool cSrcIsPlayer = pPlayer && apThis == pPlayer;
        const bool cDstIsPlayer = pPlayer && apMoveToRef == pPlayer;
        if (cSrcIsPlayer != cDstIsPlayer)
        {
            TESObjectREFR* pShared = cDstIsPlayer ? apThis : apMoveToRef;
            const bool cSharedIsContainer = pShared->baseForm && pShared->baseForm->formType == FormType::Container;
            auto* pSharedActor = Cast<Actor>(pShared);
            const bool cSharedIsDeadNpc = pSharedActor && pSharedActor->formID != pPlayer->formID && pSharedActor->IsDead();
            if (cSharedIsContainer || cSharedIsDeadNpc)
            {
                auto& modSystem = World::Get().GetModSystem();
                modSystem.GetServerModId(apItem->formID, pairedStack.BaseId);
                if (apExtraList)
                {
                    ScopedExtraDataOverride _;
                    apThis->GetItemFromExtraData(pairedStack, apExtraList);
                }
                pairedStack.Count = 0;

                if (IsStackEligibleForPairedTransfer(pairedStack))
                {
                    auto playerToken = Utils::GetLocalOwnershipToken(pPlayer->formID);
                    std::optional<Utils::ActorOwnershipToken> sharedToken;
                    bool sharedTokenReady = cSharedIsContainer;
                    if (cSharedIsDeadNpc)
                    {
                        sharedToken = Utils::GetLocalOwnershipToken(pSharedActor->formID);
                        if (!sharedToken)
                            sharedToken = Utils::GetRemoteOwnershipToken(pSharedActor->formID);
                        sharedTokenReady = sharedToken.has_value();
                    }

                    if (playerToken && sharedTokenReady)
                    {
                        isPairedTransfer = true;
                        isWithdraw = cDstIsPlayer;
                        if (isWithdraw)
                        {
                            srcServerId = sharedToken ? sharedToken->ServerId : 0u;
                            srcEpoch = sharedToken ? sharedToken->OwnershipEpoch : 0u;
                            dstServerId = playerToken->ServerId;
                            dstEpoch = playerToken->OwnershipEpoch;
                        }
                        else
                        {
                            srcServerId = playerToken->ServerId;
                            srcEpoch = playerToken->OwnershipEpoch;
                            dstServerId = sharedToken ? sharedToken->ServerId : 0u;
                            dstEpoch = sharedToken ? sharedToken->OwnershipEpoch : 0u;
                        }
                    }
                }
            }
        }
    }

    const bool cNeedBalance = cTrace || isPairedTransfer;
    const int64_t cSrcBefore = cNeedBalance ? apThis->SafeGetItemCountInInventory(apItem) : 0;
    const int64_t cDstBefore = (cNeedBalance && apMoveToRef) ? apMoveToRef->SafeGetItemCountInInventory(apItem) : 0;
    Inventory::Entry tracedEntry{};

    InventoryMutation::Tracker::Capture capture;
    InventoryMutation::Tracker::Capture pairedSrcFence;
    InventoryMutation::Tracker::Capture pairedDstFence;
    if (isPairedTransfer)
    {
        const uint32_t cFirstForm = std::min(apThis->formID, apMoveToRef->formID);
        const uint32_t cSecondForm = std::max(apThis->formID, apMoveToRef->formID);
        InventoryMutation::g_tracker.AwaitFence(pairedSrcFence, cFirstForm);
        if (cSecondForm != cFirstForm)
            InventoryMutation::g_tracker.AwaitFence(pairedDstFence, cSecondForm);
        if (cTrace)
            tracedEntry = pairedStack;
    }
    else if (ActorNativeGuard::ShouldEmitInventoryHookEvent(cOverridden))
    {
        auto& modSystem = World::Get().GetModSystem();

        Inventory::Entry item{};
        modSystem.GetServerModId(apItem->formID, item.BaseId);

        if (apExtraList)
        {
            ScopedExtraDataOverride _;
            apThis->GetItemFromExtraData(item, apExtraList);
        }

        item.Count = -aCount;

        if (cTrace)
            tracedEntry = item;

        const bool cIsDrop = ActorNativeGuard::ShouldMarkRemoveItemAsDrop(
            apThis->formType == Actor::Type, aReason == ITEM_REMOVE_REASON::kDropping);
        QueueReferenceInventoryChange(capture, apThis, InventoryChangeEvent(apThis->formID, std::move(item), cIsDrop), apMoveToRef);
    }

    spdlog::debug("Removing inventory item {:X} from {:X}", apItem->formID, apThis->formID);

    ScopedEquipOverride _;
    ScopedTransferCorrId corrScope(cTrace || isPairedTransfer);
    ScopedPairedTransferSuppression pairedSuppression(
        isPairedTransfer, apThis->formID, cDstFormId, apItem ? apItem->formID : 0u, pairedStack.BaseId, cHadOuterExtra);

    auto* pResult = TiltedPhoques::ThisCall(RealRemoveInventoryItem, apThis, apResult, apItem, aCount, aReason, apExtraList, apMoveToRef, apDropLoc, apRotate);

    const int64_t cSrcAfter = cNeedBalance ? apThis->SafeGetItemCountInInventory(apItem) : 0;
    const int64_t cDstAfter = (cNeedBalance && apMoveToRef) ? apMoveToRef->SafeGetItemCountInInventory(apItem) : 0;

    if (isPairedTransfer)
    {
        const auto cEff = ActorNativeGuard::ComputeEffectiveTransferDeltas(
            cSrcBefore, cSrcAfter, cDstBefore, cDstAfter, aCount, true);
        const int64_t cSrcRemoved = cEff.SourceDelta < 0 ? -cEff.SourceDelta : 0;
        const int64_t cDstAdded = cEff.TargetDelta > 0 ? cEff.TargetDelta : 0;
        const int64_t cEffectiveMoved = std::min(cSrcRemoved, cDstAdded);

        auto& runner = World::Get().GetRunner();
        const uint64_t cSession = runner.CaptureSession();
        int64_t pairedEmitted = 0;

        auto emitBucket = [&](Inventory::Entry aStack, int64_t aBucketQty) noexcept
        {
            if (aBucketQty <= 0 || aBucketQty > std::numeric_limits<int32_t>::max())
                return;
            aStack.BaseId = pairedStack.BaseId;
            aStack.Count = 0;
            if (IsStackEligibleForPairedTransfer(aStack))
            {
                InventoryTransferEvent transferEvent{};
                transferEvent.SourceFormId = apThis->formID;
                transferEvent.DestFormId = cDstFormId;
                transferEvent.SourceServerId = srcServerId;
                transferEvent.SourceEpoch = srcEpoch;
                transferEvent.DestServerId = dstServerId;
                transferEvent.DestEpoch = dstEpoch;
                transferEvent.Stack = std::move(aStack);
                transferEvent.Quantity = static_cast<uint32_t>(aBucketQty);
                transferEvent.IsWithdraw = isWithdraw;

                InventoryMutation::Tracker::Capture postSrcCapture;
                InventoryMutation::Tracker::Capture postDstCapture;
                InventoryMutation::QueueTransfer(postSrcCapture, postDstCapture, runner, cSession, std::move(transferEvent));
                pairedEmitted += aBucketQty;
            }
            else
            {
                // Ineligible bucket (e.g., quest/worn extra revealed on nested add): emit exact single-leg pair.
                Inventory::Entry srcLeg = aStack;
                srcLeg.Count = -static_cast<int32_t>(aBucketQty);
                InventoryMutation::Tracker::Capture remSrcCapture;
                QueueReferenceInventoryChange(remSrcCapture, apThis, InventoryChangeEvent(apThis->formID, std::move(srcLeg), false), apMoveToRef);

                Inventory::Entry dstLeg = aStack;
                dstLeg.Count = static_cast<int32_t>(aBucketQty);
                InventoryMutation::Tracker::Capture remDstCapture;
                QueueReferenceInventoryChange(remDstCapture, apMoveToRef, InventoryChangeEvent(cDstFormId, std::move(dstLeg), false), apThis);
                pairedEmitted += aBucketQty;
            }
        };

        if (cEffectiveMoved > 0)
        {
            if (!cHadOuterExtra && pairedSuppression.State.NestedBuckets.size() > 1)
            {
                // ADR17-F4: heterogeneous batch transfer — emit per-bucket without collapsing extras.
                int64_t remaining = cEffectiveMoved;
                for (auto& bucket : pairedSuppression.State.NestedBuckets)
                {
                    if (remaining <= 0)
                        break;
                    const int64_t cQty = std::min<int64_t>(remaining, bucket.Count);
                    emitBucket(bucket, cQty);
                    remaining -= cQty;
                }
            }
            else
            {
                if (!cHadOuterExtra && pairedSuppression.State.NestedBuckets.size() == 1)
                    pairedStack = pairedSuppression.State.NestedBuckets.front();
                emitBucket(pairedStack, cEffectiveMoved);
            }
        }

        // Preserve any asymmetric remainder if only one side actually changed.
        const int64_t cUnpairedSrc = cSrcRemoved - pairedEmitted;
        const int64_t cUnpairedDst = cDstAdded - pairedEmitted;
        if (cUnpairedSrc > 0 && cUnpairedSrc <= std::numeric_limits<int32_t>::max())
        {
            Inventory::Entry rem = pairedStack;
            rem.Count = -static_cast<int32_t>(cUnpairedSrc);
            InventoryMutation::Tracker::Capture remCapture;
            QueueReferenceInventoryChange(remCapture, apThis, InventoryChangeEvent(apThis->formID, std::move(rem), false), apMoveToRef);
        }
        if (cUnpairedDst > 0 && cUnpairedDst <= std::numeric_limits<int32_t>::max())
        {
            Inventory::Entry rem = pairedStack;
            rem.Count = static_cast<int32_t>(cUnpairedDst);
            InventoryMutation::Tracker::Capture remCapture;
            QueueReferenceInventoryChange(remCapture, apMoveToRef, InventoryChangeEvent(cDstFormId, std::move(rem), false), apThis);
        }
    }

    if (cTrace)
    {
        const auto cEff = ActorNativeGuard::ComputeEffectiveTransferDeltas(
            cSrcBefore, cSrcAfter, cDstBefore, cDstAfter, aCount, apMoveToRef != nullptr);
        uint32_t spawnedRefId = 0;
        if (pResult && pResult->handle.iBits != 0)
        {
            if (auto* pSpawned = TESObjectREFR::GetByHandle(pResult->handle.iBits))
                spawnedRefId = pSpawned->formID;
        }
        const uint64_t cSession = World::Get().GetRunner().CaptureSession();
        spdlog::debug(
            "inv_hook_trace hook=ref_remove corr={} override={} paired={} session={} src={:X} dst={:X} item={:X} reason={} req={} src_before={} src_after={} src_delta={} partial_src={} dst_before={} dst_after={} dst_delta={} partial_dst={} spawned={:X} hp={:.2f} ench={:X}:{:X} charge={} soul={} quest={}",
            corrScope.Current, cOverridden, isPairedTransfer, cSession, apThis->formID, cDstFormId,
            apItem->formID, static_cast<int>(aReason), aCount,
            cSrcBefore, cSrcAfter, cEff.SourceDelta, cEff.IsPartialSource,
            cDstBefore, cDstAfter, cEff.TargetDelta, cEff.IsPartialTarget,
            spawnedRefId, tracedEntry.ExtraHealth, tracedEntry.ExtraEnchantId.ModId, tracedEntry.ExtraEnchantId.BaseId,
            tracedEntry.ExtraEnchantCharge, tracedEntry.ExtraSoulLevel, tracedEntry.IsQuestItem);
    }

    return pResult;
}

void TP_MAKE_THISCALL(HookRotateX, TESObjectREFR, float aAngle)
{
    if (apThis->formType == Actor::Type)
    {
        const auto pActor = static_cast<Actor*>(apThis);
        // We don't allow remotes to move
        if (pActor->GetExtension()->IsRemote())
            return;
    }

    return TiltedPhoques::ThisCall(RealRotateX, apThis, aAngle);
}

void TP_MAKE_THISCALL(HookRotateY, TESObjectREFR, float aAngle)
{
    if (apThis->formType == Actor::Type)
    {
        const auto pActor = static_cast<Actor*>(apThis);
        // We don't allow remotes to move
        if (pActor->GetExtension()->IsRemote())
            return;
    }

    return TiltedPhoques::ThisCall(RealRotateY, apThis, aAngle);
}

void TP_MAKE_THISCALL(HookRotateZ, TESObjectREFR, float aAngle)
{
    if (apThis->formType == Actor::Type)
    {
        const auto pActor = static_cast<Actor*>(apThis);
        // We don't allow remotes to move
        if (pActor->GetExtension()->IsRemote())
            return;
    }

    return TiltedPhoques::ThisCall(RealRotateZ, apThis, aAngle);
}

void TP_MAKE_THISCALL(HookLockChange, TESObjectREFR)
{
    TiltedPhoques::ThisCall(RealLockChange, apThis);
    const auto* pLock = apThis->GetLock();
    if(pLock)
        World::Get().GetRunner().Trigger(LockChangeEvent(apThis->formID, pLock->IsLocked(), pLock->lockLevel));
    else
        World::Get().GetRunner().Trigger(LockChangeEvent(apThis->formID, false, 0));
}

static TiltedPhoques::Initializer s_objectReferencesHooks(
    []()
    {
        POINTER_SKYRIMSE(TLockChange, s_lockChange, 19512);
        // POINTER_SKYRIMSE(TSetLeveledCreature, s_SetLeveledCreature, 20231);
        POINTER_SKYRIMSE(TRotate, s_rotateX, 19787);
        POINTER_SKYRIMSE(TRotate, s_rotateY, 19788);
        POINTER_SKYRIMSE(TRotate, s_rotateZ, 19789);
        POINTER_SKYRIMSE(TActivate, s_activate, 19796);
        POINTER_SKYRIMSE(TAddInventoryItem, s_addInventoryItem, 19708);
        POINTER_SKYRIMSE(TRemoveInventoryItem, s_removeInventoryItem, 19689);
        POINTER_SKYRIMSE(TPlayAnimationAndWait, s_playAnimationAndWait, 56206);
        POINTER_SKYRIMSE(TPlayAnimation, s_playAnimation, 56205);

        RealLockChange = s_lockChange.Get();
        // RealSetLeveledCreature = s_SetLeveledCreature.Get();
        RealRotateX = s_rotateX.Get();
        RealRotateY = s_rotateY.Get();
        RealRotateZ = s_rotateZ.Get();
        RealActivate = s_activate.Get();
        RealAddInventoryItem = s_addInventoryItem.Get();
        RealRemoveInventoryItem = s_removeInventoryItem.Get();
        RealPlayAnimationAndWait = s_playAnimationAndWait.Get();
        RealPlayAnimation = s_playAnimation.Get();

        TP_HOOK(&RealLockChange, HookLockChange);
        // TP_HOOK(&RealSetLeveledCreature, HookSetLeveledCreature);
        TP_HOOK(&RealRotateX, HookRotateX);
        TP_HOOK(&RealRotateY, HookRotateY);
        TP_HOOK(&RealRotateZ, HookRotateZ);
        TP_HOOK(&RealActivate, HookActivate);
        TP_HOOK(&RealAddInventoryItem, HookAddInventoryItem);
        TP_HOOK(&RealRemoveInventoryItem, HookRemoveInventoryItem);
        TP_HOOK(&RealPlayAnimationAndWait, HookPlayAnimationAndWait);
        TP_HOOK(&RealPlayAnimation, HookPlayAnimation);
    });
