#pragma once

#include <TESObjectREFR.h>

template <class T> struct BSTEventSink;

// Very nasty work around to avoid template code duplication
namespace details
{
void InternalRegisterSink(void* apEventDispatcher, void* apSink) noexcept;
void InternalUnRegisterSink(void* apEventDispatcher, void* apSink) noexcept;
void InternalPushEvent(void* apEventDispatcher, void* apEvent) noexcept;
void InternalSendHitEvent(void* apEventDispatcher, void* apEvent) noexcept;
} // namespace details

template <class T> struct EventDispatcher
{
    void RegisterSink(BSTEventSink<T>* apSink) noexcept { details::InternalRegisterSink(reinterpret_cast<void*>(this), reinterpret_cast<void*>(apSink)); }

    void UnRegisterSink(BSTEventSink<T>* apSink) noexcept { details::InternalUnRegisterSink(reinterpret_cast<void*>(this), reinterpret_cast<void*>(apSink)); }

    void PushEvent(const T* apEvent) noexcept { details::InternalPushEvent(reinterpret_cast<void*>(this), reinterpret_cast<void*>(apEvent)); }

    uint8_t pad0[0x58];
};

struct UnknownEvent
{
};

struct BGSEventProcessedEvent
{
};

struct TESActivateEvent
{
    TESObjectREFR* object;
};

struct TESActiveEffectApplyRemove
{
    TESObjectREFR* hCaster;
    TESObjectREFR* hTarget;
    uint16_t usActiveEffectUniqueID;
    bool bIsApplied;
};

struct TESActorLocationChangeEvent
{
};

struct TESBookReadEvent
{
};

struct TESCellAttachDetachEvent
{
};

struct TESCellFullyLoadedEvent
{
};

struct TESCombatEvent
{
};

struct TESContainerChangedEvent
{
    uint32_t oldContainerID;
    uint32_t newContainerID;
    uint8_t pad8[0xC];
};

struct TESDeathEvent
{
    TESObjectREFR* pActorDying;
    TESObjectREFR* pActorKiller;
    bool isDead;
};

struct TESDestructionStageChangedEvent
{
    // Skyrim 1.7.104.0: Address Library 14158 constructs this record for dispatcher 14204.
    TESObjectREFR* pReference;
    uint32_t OldStage;
    uint32_t CurrentStage;
};
static_assert(sizeof(TESDestructionStageChangedEvent) == 0x10);
static_assert(offsetof(TESDestructionStageChangedEvent, pReference) == 0x0);
static_assert(offsetof(TESDestructionStageChangedEvent, OldStage) == 0x8);
static_assert(offsetof(TESDestructionStageChangedEvent, CurrentStage) == 0xC);

struct TESEnterBleedoutEvent
{
};

struct TESEquipEvent
{
};

struct TESFormDeleteEvent
{
};

struct TESFurnitureEvent
{
    enum class FurnitureEventType : uint32_t
    {
        kEnter = 0,
        kExit = 1
    };

    TESObjectREFR* actor;           // +0x00 (NiPointer<TESObjectREFR>, verified 1.7.104.0 ID 39912)
    TESObjectREFR* targetFurniture; // +0x08 (NiPointer<TESObjectREFR>, verified 1.7.104.0 ID 39912)
    FurnitureEventType type;        // +0x10 (0 = Enter, 1 = Exit)
};
static_assert(offsetof(TESFurnitureEvent, actor) == 0x0);
static_assert(offsetof(TESFurnitureEvent, targetFurniture) == 0x8);
static_assert(offsetof(TESFurnitureEvent, type) == 0x10);

struct TESGrabReleaseEvent
{
};

struct TESHitEvent
{
    // Verified for Skyrim 1.7.104.0 from the publisher (43849) and OnHit argument packer (54241).
    TESObjectREFR* hit;
    TESObjectREFR* hitter;
    uint32_t SourceFormId;
    uint32_t ProjectileFormId;
    uint8_t Flags;
};
static_assert(offsetof(TESHitEvent, hit) == 0x0);
static_assert(offsetof(TESHitEvent, hitter) == 0x8);
static_assert(offsetof(TESHitEvent, SourceFormId) == 0x10);
static_assert(offsetof(TESHitEvent, ProjectileFormId) == 0x14);
static_assert(offsetof(TESHitEvent, Flags) == 0x18);

struct TESLoadGameEvent
{
};

struct TESLockChangedEvent
{
};

struct TESMagicEffectApplyEvent
{
    TESObjectREFR* hTarget;
    TESObjectREFR* hCaster;
    uint32_t uiMagicEffectFormID;
};

struct TESMagicWardHitEvent
{
};

struct TESMoveAttachDetachEvent
{
};

struct TESObjectLoadedEvent
{
};

struct TESObjectREFRTranslationEvent
{
};

struct TESOpenCloseEvent
{
};

struct TESPackageEvent
{
};

struct TESInitScriptEvent
{
};

struct TESPerkEntryRunEvent
{
};

struct TESQuestInitEvent
{
    uint32_t formId;
};

struct TESQuestStageEvent
{
    void* callback;
    uint32_t formId;
    uint16_t stageId;
    bool bUnk;
};

struct TESQuestStartStopEvent
{
    uint32_t formId;
    bool started;
    bool failed;
};

struct TESQuestStageItemDoneEvent
{
    uint32_t formId;
    uint16_t stageId;
    bool unk;
};

struct TESResetEvent
{
};

struct TESResolveNPCTemplatesEvent
{
};

struct TESSceneEvent
{
    void* callback;
    uint32_t sceneFormId;
    uint32_t type; // 0 = begin, otherwise end
};
static_assert(offsetof(TESSceneEvent, type) == 0xC);

struct TESSceneActionEvent
{
    void* callback;
    uint32_t sceneFormId;
    uint32_t actionIndex;
    uint32_t questFormId;
    uint32_t aliasId;
};
static_assert(offsetof(TESSceneActionEvent, aliasId) == 0x14);

struct TESScenePhaseEvent
{
    void* callback;
    uint32_t sceneFormId;
    uint32_t phaseIndex;
    uint32_t type; // 0 = begin, otherwise end
};
static_assert(offsetof(TESScenePhaseEvent, type) == 0x10);

struct TESSellEvent
{
};

struct TESSleepStartEvent
{
};

struct TESSleepStopEvent
{
};

struct TESSpellCastEvent
{
};

struct TESPlayerBowShotEvent
{
};

struct TESTopicInfoEvent
{
    void* pCallback;
    TESObjectREFR* pSpeakerRef;
    uint32_t uiTopicInfoFormID;
    uint32_t eType; // 0 = begin, otherwise end
};
static_assert(offsetof(TESTopicInfoEvent, uiTopicInfoFormID) == 0x10);
static_assert(offsetof(TESTopicInfoEvent, eType) == 0x14);

struct TESTrackedStatsEvent
{
};

struct TESTrapHitEvent
{
};

struct TESTriggerEvent
{
    TESObjectREFR* pTrigger;
    TESObjectREFR* pActionRef;
};

struct TESTriggerEnterEvent
{
    TESObjectREFR* pTrigger;
    TESObjectREFR* pActionRef;
};

struct TESTriggerLeaveEvent
{
    TESObjectREFR* pTrigger;
    TESObjectREFR* pActionRef;
};

struct TESUniqueIDChangeEvent
{
};

struct TESSwitchRaceCompleteEvent
{
};

struct TESFastTravelEndEvent
{
};

struct EventDispatcherManager
{
    static EventDispatcherManager* Get() noexcept;

    // Dispatches through the exact function the engine uses to publish TESHitEvent (ID 38668, called by the projectile
    // impact publisher 43849). The caller keeps the referenced objects alive for the duration of the call.
    void SendHitEvent(const TESHitEvent& acEvent) noexcept;

    EventDispatcher<BGSEventProcessedEvent> eventProcessedEvent;
    EventDispatcher<TESActivateEvent> activateEvent;
    EventDispatcher<TESActiveEffectApplyRemove> activeEffectApplyRemove;
    EventDispatcher<TESActorLocationChangeEvent> actorLocationChangeEvent;
    EventDispatcher<TESBookReadEvent> bookReadEvent;
    EventDispatcher<TESCellAttachDetachEvent> cellAttachDetachEvent;
    EventDispatcher<TESCellFullyLoadedEvent> cellFullyLoadedEvent;
    EventDispatcher<UnknownEvent> unknownDispatcher8; // apply decals event
    EventDispatcher<TESCombatEvent> combatEvent;
    EventDispatcher<TESContainerChangedEvent> containerChangedEvent;
    EventDispatcher<TESDeathEvent> deathEvent;
    EventDispatcher<TESDestructionStageChangedEvent> destructionStageChangedEventDispatcher;
    EventDispatcher<TESEnterBleedoutEvent> enterBleedoutEvent;
    EventDispatcher<TESEquipEvent> equipEvent;
    EventDispatcher<TESFormDeleteEvent> formDeleteEvent;
    EventDispatcher<TESFurnitureEvent> furnitureEvent;
    EventDispatcher<TESGrabReleaseEvent> grabReleaseEvent;
    EventDispatcher<TESHitEvent> hitEvent; // validated
    EventDispatcher<TESInitScriptEvent> initScriptEvent;
    EventDispatcher<TESLoadGameEvent> loadGameEvent;
    EventDispatcher<TESLockChangedEvent> lockChangedEvent;
    EventDispatcher<TESMagicEffectApplyEvent> magicEffectApplyEvent;
    EventDispatcher<TESMagicWardHitEvent> magicWardHitEvent;
    EventDispatcher<TESMoveAttachDetachEvent> moveAttachDetachEvent;
    EventDispatcher<TESObjectLoadedEvent> objectLoadedEvent;
    EventDispatcher<TESObjectREFRTranslationEvent> objectREFRTranslationEvent;
    EventDispatcher<TESOpenCloseEvent> openCloseEvent;
    EventDispatcher<TESPackageEvent> packageEvent;
    EventDispatcher<TESPerkEntryRunEvent> perkEntryRunEvent;
    EventDispatcher<TESQuestInitEvent> questInitEvent; // 9F8
    EventDispatcher<TESQuestStageEvent> questStageEvent;
    EventDispatcher<TESQuestStageItemDoneEvent> questStageItemDoneEvent; // AA8, validated StageItemFinishedCallback::TriggerItemDoneEvent
    EventDispatcher<TESQuestStartStopEvent> questStartStopEvent;         // TESResolveNPCTemplatesEvent
    EventDispatcher<TESResetEvent> resetEvent;                           // validated 0xB58
    EventDispatcher<TESResolveNPCTemplatesEvent> resolveNPCTemplatesEvent;
    EventDispatcher<TESSceneEvent> sceneEvent;
    EventDispatcher<TESSceneActionEvent> sceneActionEvent;
    EventDispatcher<TESScenePhaseEvent> scenePhaseEvent;
    EventDispatcher<TESSellEvent> sellEvent;
    EventDispatcher<TESSleepStartEvent> unknownDispatcher39;
    EventDispatcher<TESSleepStopEvent> sleepStopEvent;
    EventDispatcher<TESSpellCastEvent> spellCastEvent;
    EventDispatcher<TESPlayerBowShotEvent> unknownDispatcher42;
    EventDispatcher<TESTopicInfoEvent> topicInfoEvent;
    EventDispatcher<TESTrackedStatsEvent> trackedStatsEvent;
    EventDispatcher<TESTrapHitEvent> trapHitEvent;
    EventDispatcher<TESTriggerEvent> triggerEvent;
    EventDispatcher<TESTriggerEnterEvent> triggerEnterEvent;
    EventDispatcher<TESTriggerLeaveEvent> triggerLeaveEvent;
    EventDispatcher<TESUniqueIDChangeEvent> uniqueIDChangeEvent;
    EventDispatcher<UnknownEvent> unknownDispatcher50; // waitevent
    EventDispatcher<UnknownEvent> unknownDispatcher51; // TESWaitStopEvent
    EventDispatcher<TESSwitchRaceCompleteEvent> switchRaceCompleteEvent;
    EventDispatcher<TESFastTravelEndEvent> fastTravelEndEvent;
};

// constexpr auto x = offsetof(EventDispatcherManager, unkx);

static_assert(sizeof(EventDispatcherManager) == 4752);
static_assert(offsetof(EventDispatcherManager, activateEvent) == 88);
static_assert(offsetof(EventDispatcherManager, deathEvent) == 880);
static_assert(offsetof(EventDispatcherManager, destructionStageChangedEventDispatcher) == 0x3C8);
static_assert(offsetof(EventDispatcherManager, hitEvent) == 0x5D8);
static_assert(offsetof(EventDispatcherManager, lockChangedEvent) == 1760);
static_assert(offsetof(EventDispatcherManager, furnitureEvent) == 1320);
static_assert(offsetof(EventDispatcherManager, resetEvent) == 2904);
static_assert(offsetof(EventDispatcherManager, trackedStatsEvent) == 3872);
static_assert(offsetof(EventDispatcherManager, triggerEvent) == 4048);
static_assert(offsetof(EventDispatcherManager, switchRaceCompleteEvent) == 4576);
static_assert(offsetof(EventDispatcherManager, fastTravelEndEvent) == 4664);
static_assert(offsetof(EventDispatcherManager, questInitEvent) == 0x9F8);
static_assert(offsetof(EventDispatcherManager, questStageEvent) == 0xA50);
static_assert(offsetof(EventDispatcherManager, questStartStopEvent) == 0xB00);
static_assert(offsetof(EventDispatcherManager, sceneEvent) == 0xC08);
static_assert(offsetof(EventDispatcherManager, sceneActionEvent) == 0xC60);
static_assert(offsetof(EventDispatcherManager, scenePhaseEvent) == 0xCB8);
static_assert(offsetof(EventDispatcherManager, topicInfoEvent) == 0xEC8);
