#pragma once

#include <atomic>
#include <cstdint>
#include <discord.h>

class DiscordService final : public entt::registry
{
public:
    DiscordService(entt::dispatcher&);
    ~DiscordService();

    bool Init();

    // noop currently
    void Update();

    uint64_t GetUserId() const noexcept { return m_userId.load(std::memory_order_relaxed); }

    // update the presence state
    // then request an update
    inline auto& GetPresence() { return m_ActivityState; }
    void UpdatePresence(bool newTimeStamp);

    void WndProcHandler(HWND, UINT, WPARAM, LPARAM);

private:
    void InitOverlay(struct IDXGISwapChain*);
    void OnLocationChangeEvent() noexcept;

    entt::scoped_connection m_cellChangeConnection;

    bool m_bCustomPresence = false;
    bool m_bOverlayEnabled = false;
    std::atomic<bool> m_stopRequested{false};

    IDiscordCore* m_pCore = nullptr;
    IDiscordUserManager* m_pUserMgr = nullptr;
    IDiscordActivityManager* m_pActivity = nullptr;
    IDiscordApplicationManager* m_pAppMgr = nullptr;
    IDiscordOverlayManager* m_pOverlayMgr = nullptr;

    std::atomic<uint64_t> m_userId{0};
    DiscordActivity m_ActivityState{};

    uint32_t m_lastLocationId = 0;
    uint32_t m_lastWorldspaceId = 0;

    static void OnUserUpdate(void* userp);

    static IDiscordUserEvents s_mUserEvents;
};
