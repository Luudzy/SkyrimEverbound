#include <TiltedOnlinePCH.h>

#include <EngineBridge/EnvironmentTrace.h>

#if (!IS_MASTER) && !defined(TP_SKYRIM_1_6_1170)
#include <Games/Events.h>

#include <atomic>

namespace EngineBridge::EnvironmentTrace
{
namespace
{
std::atomic<bool> s_enabled{false};
EventDispatcher<TESDestructionStageChangedEvent>* s_pDispatcher = nullptr;

struct StageSink final : BSTEventSink<TESDestructionStageChangedEvent>
{
    BSTEventResult OnEvent(const TESDestructionStageChangedEvent* apEvent,
                           const EventDispatcher<TESDestructionStageChangedEvent>*) noexcept override
    {
        if (!IsEnabled() || !apEvent || !apEvent->pReference)
            return BSTEventResult::kOk;

        // Skyrim retains the reference only for immediate dispatch. Copy the ID and never queue the pointer.
        const uint32_t cFormId = apEvent->pReference->formID;
        switch (cFormId)
        {
        case 0x0009B0E1: // Lamps
        case 0x0009B0E2:
        case 0x0009B0DE: // Oil pools
        case 0x0009B0DF:
        case 0x0009B0E0:
        case 0x0009B0E3:
        case 0x0009B0E6:
            spdlog::info("environment_trace stage ref={:08X} old={} current={}", cFormId,
                         apEvent->OldStage, apEvent->CurrentStage);
            break;
        default:
            break;
        }
        return BSTEventResult::kOk;
    }
};

StageSink s_sink;
}

void Start() noexcept
{
    char optIn[2]{};
    if (s_pDispatcher || GetEnvironmentVariableA("TP_ENVIRONMENT_TRACE", optIn, sizeof(optIn)) != 1 || optIn[0] != '1')
        return;

    auto* pManager = EventDispatcherManager::Get();
    if (!pManager)
        return;
    auto* pDispatcher = &pManager->destructionStageChangedEventDispatcher;
    pDispatcher->RegisterSink(&s_sink);
    s_pDispatcher = pDispatcher;
    s_enabled.store(true, std::memory_order_release);
    spdlog::info("environment_trace started");
}

void Stop() noexcept
{
    s_enabled.store(false, std::memory_order_release);
    if (s_pDispatcher)
    {
        s_pDispatcher->UnRegisterSink(&s_sink);
        s_pDispatcher = nullptr;
    }
}

bool IsEnabled() noexcept
{
    return s_enabled.load(std::memory_order_acquire);
}
}
#endif
