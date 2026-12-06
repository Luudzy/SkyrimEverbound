#include <TiltedOnlinePCH.h>

#include <Games/References.h>

#include <Forms/BGSAction.h>
#include <Forms/TESIdleForm.h>

#include <Structs/ActionEvent.h>

#include <Games/Animation/ActorMediator.h>
#include <Games/Animation/TESActionData.h>

#include <Misc/BSFixedString.h>

#include <World.h>

TP_THIS_FUNCTION(TPerformAction, uint8_t, ActorMediator, TESActionData* apAction);
static TPerformAction* RealPerformAction;

// TODO: make scoped override
thread_local bool g_forceAnimation = false;
// Tracks the result of PerformAction for a specific actor during Actor::SetWeaponDrawnEx (#810).
thread_local Actor* g_trackedActionActor = nullptr;
thread_local int g_trackedActionResult = -1;

uint8_t TP_MAKE_THISCALL(HookPerformAction, ActorMediator, TESActionData* apAction)
{
    Actor* pActor = apAction->actor;
    if (pActor->GetExtension()->IsRemote())
    {
        // Native actions on replicas may run under the override, but must never be published.
        if (g_forceAnimation)
        {
            const uint8_t cResult = TiltedPhoques::ThisCall(RealPerformAction, apThis, apAction);
            if (g_trackedActionActor == pActor)
                g_trackedActionResult = cResult;
            return cResult;
        }
        return 0;
    }

    // The original can reenter the engine. Retain the native reference while capturing its output.
    GamePtr<Actor> actor = apAction->actor;
    ActionEvent action;
    action.State1 = actor->actorState.flags1;
    action.State2 = actor->actorState.flags2;
    action.Type = apAction->unkInput | (apAction->someFlag ? 0x4 : 0);
    action.Tick = World::Get().GetTick();
    action.ActorId = actor->formID;
    action.ActionId = apAction->action->formID;
    action.TargetId = apAction->target ? apAction->target->formID : 0;

    actor->SaveAnimationVariables(action.Variables);

    const uint8_t cResult = TiltedPhoques::ThisCall(RealPerformAction, apThis, apAction);
    if (g_trackedActionActor == pActor)
        g_trackedActionResult = cResult;

    // A nested action may change which actor is current or relinquish local ownership.
    if (*apAction->actor != *actor || actor->formID != action.ActorId || actor->GetExtension()->IsRemote() || apAction->someFlag == 1)
        return cResult;

    action.EventName = apAction->eventName.AsAscii();
    action.TargetEventName = apAction->targetEventName.AsAscii();
    action.IdleId = apAction->idleForm ? apAction->idleForm->formID : 0;

    if (cResult)
        ActorLatestAction::Store(action.ActorId, action);

    World::Get().GetRunner().Trigger(action);
    return cResult;
}

ActorMediator* ActorMediator::Get() noexcept
{
    POINTER_SKYRIMSE(ActorMediator*, s_actorMediator, 403567);

    return *(s_actorMediator.Get());
}

bool ActorMediator::PerformAction(TESActionData* apAction) noexcept
{
    const auto res = TiltedPhoques::ThisCall(RealPerformAction, this, apAction);

    return res != 0;
}

bool ActorMediator::ForceAction(TESActionData* apAction) noexcept
{
    TP_THIS_FUNCTION(TAnimationStep, uint8_t, ActorMediator, TESActionData*);
    using TApplyAnimationVariables = void*(void*, TESActionData*);

    POINTER_SKYRIMSE(TApplyAnimationVariables, ApplyAnimationVariables, 39004);
    POINTER_SKYRIMSE(TAnimationStep, PerformComplexAction, 38953);
    POINTER_SKYRIMSE(void*, qword_142F271B8, 403566);

    uint8_t result = 0;

    auto pActor = static_cast<Actor*>(apAction->actor);
    if (pActor)
    {
        result = TiltedPhoques::ThisCall(PerformComplexAction, this, apAction);

        ApplyAnimationVariables(*qword_142F271B8.Get(), apAction);
    }

    return result;
}

ActionInput::ActionInput(uint32_t aParam1, Actor* apActor, BGSAction* apAction, TESObjectREFR* apTarget)
{
    // skip vtable as we never use this directly
    actor = apActor;
    target = apTarget;
    action = apAction;
    unkInput = aParam1;
}

void ActionInput::Release()
{
    actor.Release();
    target.Release();
}

ActionOutput::ActionOutput()
    : eventName("")
    , targetEventName("")
{
    // skip vtable as we never use this directly

    result = 0;
    targetIdleForm = nullptr;
    idleForm = nullptr;
    unk1 = 0;
}

void ActionOutput::Release()
{
    eventName.Release();
    targetEventName.Release();
}

BGSActionData::BGSActionData(uint32_t aParam1, Actor* apActor, BGSAction* apAction, TESObjectREFR* apTarget)
    : ActionInput(aParam1, apActor, apAction, apTarget)
{
    // skip vtable as we never use this directly
    someFlag = 0;
}

TESActionData::TESActionData(uint32_t aParam1, Actor* apActor, BGSAction* apAction, TESObjectREFR* apTarget)
    : BGSActionData(aParam1, apActor, apAction, apTarget)
{
    POINTER_SKYRIMSE(void*, s_vtbl, 188603);

    someFlag = false;

    *reinterpret_cast<void**>(this) = s_vtbl.Get();
}

TESActionData::~TESActionData()
{
    ActionOutput::Release();
    ActionInput::Release();
}

static TiltedPhoques::Initializer s_animationHook(
    []()
    {
        POINTER_SKYRIMSE(TPerformAction, performAction, 38949);

        RealPerformAction = performAction.Get();

        TP_HOOK(&RealPerformAction, HookPerformAction);
    });
