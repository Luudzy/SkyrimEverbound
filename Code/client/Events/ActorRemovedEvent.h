#pragma once

/**
 * @brief Dispatched whenever an actor has been unloaded from the environment.
 */
struct ActorRemovedEvent
{
    explicit ActorRemovedEvent(const uint32_t aFormId, const uint64_t aNativeInstanceId = 0)
        : FormId(aFormId)
        , NativeInstanceId(aNativeInstanceId)
    {
    }

    uint32_t FormId;
    uint64_t NativeInstanceId;
};
