#pragma once

#include <DeferredTaskQueue.h>

struct UpdateEvent;
struct DisconnectedEvent;

/**
 * @brief Dispatches events on the main update thread without holding queue locks across callbacks.
 */
struct RunnerService
{
    RunnerService(entt::dispatcher& aDispatcher) noexcept;
    ~RunnerService() noexcept;

    TP_NOCOPYMOVE(RunnerService);

    /**
     * @brief Executes all queued events every frame.
     */
    void OnUpdate(const UpdateEvent& acUpdateEvent) noexcept;

    /**
     * @brief Cancels pending session-scoped tasks when a session disconnects.
     */
    void CancelSession() noexcept;

    /**
     * @brief Closes the queue and discards pending tasks during World teardown.
     */
    void Shutdown() noexcept;

    /**
     * @brief Queues an event for OnUpdate() to execute.
     */
    template <class T> void Trigger(T acEvent)
    {
        m_runner.Enqueue([event = std::move(acEvent), this]() { m_dispatcher.trigger(std::move(event)); }, false);
    }

    /**
     * @brief Queues a lambda for OnUpdate() to execute.
     */
    bool Queue(std::function<void()> aFunctor) noexcept;

    template <class T> bool TriggerForSession(uint64_t aSession, T aEvent) noexcept
    {
        return QueueForSession(aSession, [event = std::move(aEvent), this]() { m_dispatcher.trigger(std::move(event)); });
    }

    /**
     * @brief Queues a session-scoped lambda that is cancelled on disconnect or shutdown.
     */
    bool QueueForSession(std::function<void()> aFunctor) noexcept;
    [[nodiscard]] uint64_t CaptureSession() const noexcept { return m_runner.GetSessionGeneration(); }
    bool QueueForSession(uint64_t aSession, std::function<void()> aFunctor) noexcept
    {
        return m_runner.EnqueueForSession(aSession, std::move(aFunctor));
    }

private:
    void OnDisconnected(const DisconnectedEvent& acEvent) noexcept;

    entt::dispatcher& m_dispatcher;
    DeferredTaskQueue m_runner;
    std::atomic<uint64_t> m_lastLoggedDrops{0};
    entt::scoped_connection m_disconnectedConnection;
};
