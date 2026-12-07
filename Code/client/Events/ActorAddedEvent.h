#pragma once

/**
 * @brief Dispatched whenever a new loaded actor has been detected in the environment.
 */
struct ActorAddedEvent
{
    explicit ActorAddedEvent(const uint32_t aFormId, const uint64_t aNativeInstanceId = 0)
        : FormId(aFormId)
        , NativeInstanceId(aNativeInstanceId)
    {
    }

    uint32_t FormId;
    uint64_t NativeInstanceId;
};
