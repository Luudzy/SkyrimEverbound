#include <TiltedOnlinePCH.h>

#include <Services/RunnerService.h>

#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>
#include <Utils.h>

namespace
{
constexpr size_t kMaxTasksPerFrame = 512;
constexpr uint64_t kFrameBudgetUs = 4000;
} // namespace

RunnerService::RunnerService(entt::dispatcher& aDispatcher) noexcept
    : m_dispatcher(aDispatcher)
    , m_disconnectedConnection(aDispatcher.sink<DisconnectedEvent>().connect<&RunnerService::OnDisconnected>(this))
{
}

RunnerService::~RunnerService() noexcept
{
    Shutdown();
}

void RunnerService::OnDisconnected(const DisconnectedEvent&) noexcept
{
    CancelSession();
}

void RunnerService::CancelSession() noexcept
{
    m_runner.CancelSession();
}

void RunnerService::Shutdown() noexcept
{
    m_runner.Shutdown();
}

bool RunnerService::Queue(std::function<void()> aFunctor) noexcept
{
    return m_runner.Enqueue(std::move(aFunctor), false);
}

bool RunnerService::QueueForSession(std::function<void()> aFunctor) noexcept
{
    return m_runner.Enqueue(std::move(aFunctor), true);
}

void RunnerService::OnUpdate(const UpdateEvent& acUpdateEvent) noexcept
{
    Utils::NoteUpdateThread();
    const auto cResult = m_runner.Drain(kMaxTasksPerFrame, kFrameBudgetUs);

    const uint64_t cDrops = m_runner.DroppedOverflow();
    uint64_t lastLogged = m_lastLoggedDrops.load(std::memory_order_relaxed);
    if (cDrops > lastLogged && m_lastLoggedDrops.compare_exchange_strong(lastLogged, cDrops, std::memory_order_relaxed))
    {
        spdlog::warn(
            "RunnerService queue overflow: total_dropped={} capacity={} peak={}",
            cDrops, m_runner.Capacity(), m_runner.PeakPending());
    }

    if (cResult.HitBudget && cResult.Deferred > 0)
    {
        spdlog::debug(
            "RunnerService frame budget reached: executed={} deferred={} cancelled={} pending={} shallow_pending_bytes={} oldest_batch_us={} drain_us={}",
            cResult.Executed, cResult.Deferred, cResult.Cancelled, cResult.Pending, cResult.ShallowPendingBytes,
            cResult.OldestBatchUs, cResult.ElapsedUs);
    }
}
