#include <TiltedOnlinePCH.h>

#include <EngineBridge/EnvironmentTrace.h>

#if (!IS_MASTER) && !defined(TP_SKYRIM_1_6_1170)
#include <Games/Events.h>

#include <array>
#include <atomic>
#include <new>

namespace EngineBridge::EnvironmentTrace
{
namespace
{
struct StageRecord
{
    uint64_t TickMs;
    uint32_t ThreadId;
    uint32_t FormId;
    uint32_t OldStage;
    uint32_t CurrentStage;
};

struct StageSink final : BSTEventSink<TESDestructionStageChangedEvent>
{
    BSTEventResult OnEvent(const TESDestructionStageChangedEvent* apEvent,
                           const EventDispatcher<TESDestructionStageChangedEvent>*) noexcept override
    {
        if (!apEvent || !apEvent->pReference)
            return BSTEventResult::kOk;

        // Skyrim retains the reference during immediate dispatch. Never queue the pointer.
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
            break;
        default:
            return BSTEventResult::kOk;
        }

        // The native dispatcher holds its lock here. Keep the callback bounded and never wait.
        const StageRecord cRecord{GetTickCount64(), GetCurrentThreadId(), cFormId, apEvent->OldStage, apEvent->CurrentStage};
        const std::unique_lock cLock(m_mutex, std::try_to_lock);
        if (cLock.owns_lock() && m_pending < m_records.size())
            m_records[m_pending++] = cRecord;
        else
            m_dropped.fetch_add(1, std::memory_order_relaxed);

        return BSTEventResult::kOk;
    }

    void Flush() noexcept
    {
        std::array<StageRecord, 32> records;
        size_t count = 0;
        {
            const std::unique_lock cLock(m_mutex, std::try_to_lock);
            if (!cLock.owns_lock())
                return;
            count = m_pending;
            for (size_t i = 0; i < count; ++i)
                records[i] = m_records[i];
            m_pending = 0;
        }

        for (size_t i = 0; i < count; ++i)
        {
            const auto& cRecord = records[i];
            spdlog::info("environment_trace stage tick_ms={} native_thread={} ref={:08X} old={} current={}",
                         cRecord.TickMs, cRecord.ThreadId, cRecord.FormId, cRecord.OldStage, cRecord.CurrentStage);
        }
        const uint32_t cDropped = m_dropped.exchange(0, std::memory_order_relaxed);
        if (cDropped != 0)
            spdlog::warn("environment_trace stage_dropped count={}", cDropped);
    }

private:
    std::mutex m_mutex;
    std::array<StageRecord, 32> m_records{};
    size_t m_pending = 0;
    std::atomic<uint32_t> m_dropped{0};
};

// The immersive launcher has no matching EndMain call. A single opt-in sink lives until
// process exit so the engine can never dispatch into a destroyed C++ object.
std::atomic<StageSink*> s_pSink{nullptr};
}

void Start() noexcept
{
    char optIn[2]{};
    if (IsEnabled() || GetEnvironmentVariableA("TP_ENVIRONMENT_TRACE", optIn, sizeof(optIn)) != 1 || optIn[0] != '1')
        return;

    auto* pManager = EventDispatcherManager::Get();
    if (!pManager)
        return;
    auto* pSink = new (std::nothrow) StageSink;
    if (!pSink)
        return;

    pManager->destructionStageChangedEventDispatcher.RegisterSink(pSink);
    s_pSink.store(pSink, std::memory_order_release);
    spdlog::info("environment_trace started");
}

void Flush() noexcept
{
    auto* pSink = s_pSink.load(std::memory_order_acquire);
    if (pSink)
        pSink->Flush();
}

bool IsEnabled() noexcept
{
    return s_pSink.load(std::memory_order_acquire) != nullptr;
}
}
#endif
