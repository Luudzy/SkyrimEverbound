#include <TiltedOnlinePCH.h>

#include <Events/EventDispatcher.h>

namespace details
{
void InternalRegisterSink(void* apEventDispatcher, void* apSink) noexcept
{
    TP_THIS_FUNCTION(TRegisterSink, void, void, void* apSink);

    // SkyrimVM ctor RegisterSinks
    POINTER_SKYRIMSE(TRegisterSink, s_registerSink, 54425);

    TiltedPhoques::ThisCall(s_registerSink, apEventDispatcher, apSink);
}

void InternalUnRegisterSink(void* apEventDispatcher, void* apSink) noexcept
{
    TP_THIS_FUNCTION(TUnRegisterSink, void, void, void* apSink);

    // SkyrimVM dtor UnRegisterSinks
    POINTER_SKYRIMSE(TUnRegisterSink, s_unregisterSink, 54522);

    TiltedPhoques::ThisCall(s_unregisterSink, apEventDispatcher, apSink);
}

void InternalPushEvent(void* apEventDispatcher, void* apEvent) noexcept
{
    TP_THIS_FUNCTION(TPushEvent, void, void, void* apSink);

    // "Failed to setup moving reference because it has no parent cell or no 3D" after interlocked
    POINTER_SKYRIMSE(TPushEvent, s_pushEvent, 19364);

    TiltedPhoques::ThisCall(s_pushEvent, apEventDispatcher, apEvent);
}
void InternalSendHitEvent(void* apEventDispatcher, void* apEvent) noexcept
{
    TP_THIS_FUNCTION(TSendHitEvent, void, void, void* apEvent);

    // BSTEventSource<TESHitEvent>::SendEvent, verified on 1.7.104.0: the projectile impact publisher (ID 43849) builds
    // the event on its stack with both references retained and calls this function with the dispatcher at manager
    // offset 0x5D8.
    POINTER_SKYRIMSE(TSendHitEvent, s_sendHitEvent, 38668);

    TiltedPhoques::ThisCall(s_sendHitEvent, apEventDispatcher, apEvent);
}
} // namespace details

void EventDispatcherManager::SendHitEvent(const TESHitEvent& acEvent) noexcept
{
    details::InternalSendHitEvent(reinterpret_cast<void*>(&hitEvent), const_cast<TESHitEvent*>(&acEvent));
}

EventDispatcherManager* EventDispatcherManager::Get() noexcept
{
    using TGetEventDispatcherManager = EventDispatcherManager*();

    POINTER_SKYRIMSE(TGetEventDispatcherManager, s_getEventDispatcherManager, 14298);

    return s_getEventDispatcherManager.Get()();
}
