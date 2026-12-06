#pragma once

#include <array>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

// Where each overlay UI command runs (AUD-MEM-03). CEF delivers ui-event messages on its own UI thread
// (multi_threaded_message_loop), while World, services, the transport, the ECS and every engine object belong to the game
// thread. Only commands that touch none of them may run inline; everything else copies its arguments on the CEF thread
// and is queued to the game thread's runner. Header-only and free of client dependencies so the table can be tested.
namespace OverlayCommands
{
enum class Thread
{
    CefInline, // touches no game state (e.g. opening a web page)
    Game,
    Session
};

struct Route
{
    std::string_view Name;
    Thread Where;
    size_t PayloadSize;
};

inline constexpr std::array kRoutes{
    Route{"connect", Thread::Game, 3},
    Route{"disconnect", Thread::Session, 0},
    Route{"revealPlayers", Thread::Session, 0},
    Route{"sendMessage", Thread::Session, 2},
    Route{"setTime", Thread::Session, 2},
    Route{"launchParty", Thread::Session, 0},
    Route{"leaveParty", Thread::Session, 0},
    Route{"createPartyInvite", Thread::Session, 1},
    Route{"acceptPartyInvite", Thread::Session, 1},
    Route{"kickPartyMember", Thread::Session, 1},
    Route{"changePartyLeader", Thread::Session, 1},
    Route{"teleportToPlayer", Thread::Session, 1},
    Route{"toggleDebugUI", Thread::Game, 0},
    Route{"openPlayGuide", Thread::CefInline, 0},
};

[[nodiscard]] constexpr const Route* Find(const std::string_view aName) noexcept
{
    for (const auto& route : kRoutes)
    {
        if (route.Name == aName)
            return &route;
    }
    return nullptr;
}

// The renderer sends this stamp with the action. Capturing the current generation
// at first browser receipt alone cannot identify an earlier renderer session.
[[nodiscard]] inline bool MatchesSession(std::string_view aStamp, uint64_t aSession)
{
    return aSession != 0 && aStamp == std::to_string(aSession);
}

[[nodiscard]] constexpr bool IsConnectRequest(std::string_view aRequest) noexcept
{
    return aRequest.size() == 32;
}

[[nodiscard]] constexpr bool MatchesConnectRequest(std::string_view aRequest, std::string_view aCurrentRequest) noexcept
{
    return IsConnectRequest(aRequest) && aRequest == aCurrentRequest;
}

template <class Runner, class Task>
bool Admit(Thread aThread, Runner& aRunner, uint64_t aSession, Task&& aTask)
{
    if (aThread == Thread::Session)
        return aRunner.QueueForSession(aSession, std::forward<Task>(aTask));

    return aThread == Thread::Game && aRunner.Queue(std::forward<Task>(aTask));
}

// Owned by both the world and its CEF client. Close waits for game-state
// access already inside the gate, and surviving CEF callbacks never enter again.
class Ingress
{
public:
    template <class Callback> bool WhileOpen(Callback&& aCallback)
    {
        {
            const std::lock_guard lock(m_mutex);
            if (m_closed)
                return false;

            ++m_active;
        }

        const Access cAccess{*this};
        aCallback();
        return true;
    }

    void Close() noexcept
    {
        std::unique_lock lock(m_mutex);
        m_closed = true;
        m_idle.wait(lock, [this]() { return m_active == 0; });
    }

private:
    struct Access
    {
        Ingress& Gate;
        ~Access()
        {
            const std::lock_guard lock(Gate.m_mutex);
            if (--Gate.m_active == 0 && Gate.m_closed)
                Gate.m_idle.notify_all();
        }
    };

    std::mutex m_mutex;
    std::condition_variable m_idle;
    size_t m_active{0};
    bool m_closed{false};
};

// Arguments copied out of the CEF list on the CEF thread; the game-thread handler reads only these.
inline constexpr size_t kMaxArguments = 3;
} // namespace OverlayCommands
