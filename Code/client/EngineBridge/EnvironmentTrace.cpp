#include <TiltedOnlinePCH.h>

#include <EngineBridge/EnvironmentTrace.h>

#if (!IS_MASTER) && !defined(TP_SKYRIM_1_6_1170)
#include <Games/Events.h>

#include <array>
#include <atomic>
#include <new>
#include <type_traits>
#include <variant>

namespace EngineBridge::EnvironmentTrace
{
namespace
{
bool IsFixture(uint32_t aFormId) noexcept
{
    switch (aFormId)
    {
    case 0x0009B0E1: // Lamps
    case 0x0009B0E2:
    case 0x0009B0DE: // Oil pools
    case 0x0009B0DF:
    case 0x0009B0E0:
    case 0x0009B0E3:
    case 0x0009B0E6:
        return true;
    default:
        return false;
    }
}

struct StageRecord
{
    uint32_t FormId;
    uint32_t OldStage;
    uint32_t CurrentStage;
};

struct HitRecord
{
    uint32_t TargetFormId;
    uint32_t AttackerFormId;
    uint32_t SourceFormId;
    uint32_t ProjectileFormId;
    uint8_t Flags;
};

struct TraceRecord
{
    uint64_t TickMs;
    uint32_t ThreadId;
    std::variant<StageRecord, HitRecord> Event;
};
static_assert(std::is_trivially_copyable_v<TraceRecord>);

struct EnvironmentSink final : BSTEventSink<TESDestructionStageChangedEvent>, BSTEventSink<TESHitEvent>
{
    BSTEventResult OnEvent(const TESDestructionStageChangedEvent* apEvent,
                           const EventDispatcher<TESDestructionStageChangedEvent>*) noexcept override
    {
        if (apEvent && apEvent->pReference && IsFixture(apEvent->pReference->formID))
            Record(StageRecord{apEvent->pReference->formID, apEvent->OldStage, apEvent->CurrentStage});

        return BSTEventResult::kOk;
    }

    BSTEventResult OnEvent(const TESHitEvent* apEvent, const EventDispatcher<TESHitEvent>*) noexcept override
    {
        if (!apEvent || !apEvent->hit)
            return BSTEventResult::kOk;

        const uint32_t cTarget = apEvent->hit->formID;
        // Actor controls use the two bandits in this same Bleak Falls interior.
        if (IsFixture(cTarget) || cTarget == 0x00039FE2 || cTarget == 0x00039FE4)
        {
            const uint32_t cAttacker = apEvent->hitter ? apEvent->hitter->formID : 0;
            Record(HitRecord{cTarget, cAttacker, apEvent->SourceFormId, apEvent->ProjectileFormId, apEvent->Flags});
        }

        return BSTEventResult::kOk;
    }

    void Flush() noexcept
    {
        std::array<TraceRecord, 32> records;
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
            const TraceRecord& cRecord = records[i];
            if (const auto* pStage = std::get_if<StageRecord>(&cRecord.Event))
            {
                spdlog::info("environment_trace stage tick_ms={} native_thread={} ref={:08X} old={} current={}",
                             cRecord.TickMs, cRecord.ThreadId, pStage->FormId, pStage->OldStage, pStage->CurrentStage);
            }
            else if (const auto* pHit = std::get_if<HitRecord>(&cRecord.Event))
            {
                spdlog::info("environment_trace hit tick_ms={} native_thread={} target={:08X} attacker={:08X} "
                             "source_form={:08X} projectile_form={:08X} flags={:02X}",
                             cRecord.TickMs, cRecord.ThreadId, pHit->TargetFormId, pHit->AttackerFormId, pHit->SourceFormId,
                             pHit->ProjectileFormId, pHit->Flags);
            }
        }
        const uint32_t cDropped = m_dropped.exchange(0, std::memory_order_relaxed);
        if (cDropped != 0)
            spdlog::warn("environment_trace event_dropped count={}", cDropped);
    }

private:
    void Record(std::variant<StageRecord, HitRecord> aEvent) noexcept
    {
        // The native dispatcher retains the references during the callback. Queue only scalars and never wait.
        const TraceRecord cRecord{GetTickCount64(), GetCurrentThreadId(), aEvent};
        const std::unique_lock cLock(m_mutex, std::try_to_lock);
        if (cLock.owns_lock() && m_pending < m_records.size())
            m_records[m_pending++] = cRecord;
        else
            m_dropped.fetch_add(1, std::memory_order_relaxed);
    }

    std::mutex m_mutex;
    std::array<TraceRecord, 32> m_records{};
    size_t m_pending = 0;
    std::atomic<uint32_t> m_dropped{0};
};

// The immersive launcher has no matching EndMain call. A single opt-in sink lives until
// process exit so the engine can never dispatch into a destroyed C++ object.
std::atomic<EnvironmentSink*> s_pSink{nullptr};
}

void Start() noexcept
{
    char optIn[2]{};
    if (IsEnabled() || GetEnvironmentVariableA("TP_ENVIRONMENT_TRACE", optIn, sizeof(optIn)) != 1 || optIn[0] != '1')
        return;

    auto* pManager = EventDispatcherManager::Get();
    if (!pManager)
        return;
    auto* pSink = new (std::nothrow) EnvironmentSink;
    if (!pSink)
        return;

    pManager->destructionStageChangedEventDispatcher.RegisterSink(pSink);
    pManager->hitEvent.RegisterSink(pSink);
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
