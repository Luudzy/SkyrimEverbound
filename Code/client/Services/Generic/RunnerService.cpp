#include <TiltedOnlinePCH.h>

#include <Services/RunnerService.h>

#include <Events/DisconnectedEvent.h>
#include <Events/UpdateEvent.h>
#include <Utils.h>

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
    m_runner.Drain();
}
