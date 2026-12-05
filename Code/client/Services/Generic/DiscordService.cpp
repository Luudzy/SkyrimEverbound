#include <TiltedOnlinePCH.h>

#include "Services/DiscordService.h"
#include "Events/UpdateEvent.h"

#include <TiltedCore/Filesystem.hpp>
#include <PlayerCharacter.h>
#include <Forms/TESWorldSpace.h>

#include <base/threading/ThreadUtils.h>
#include <Events/LocationChangeEvent.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#define DISCORD_OVERLAY_ENABLE 0

struct DiscordService::Runtime
{
    void PublishActivity(const DiscordActivity& acActivity)
    {
        const std::lock_guard lock(ActivityMutex);
        PendingActivity = acActivity;
    }

    void Pump()
    {
        Base::SetCurrentThreadName("DiscordCallbacks");
        while (!StopRequested.load(std::memory_order_relaxed))
        {
            EDiscordResult result;
            {
                const std::lock_guard lock(SdkMutex);
                std::optional<DiscordActivity> activity;
                {
                    const std::lock_guard activityLock(ActivityMutex);
                    activity = std::exchange(PendingActivity, std::nullopt);
                }

                if (activity)
                {
                    PublishedActivity = *activity;
                    Activity->update_activity(Activity, &PublishedActivity, nullptr,
                        [](void*, EDiscordResult aResult)
                        {
                            if (aResult != DiscordResult_Ok)
                                spdlog::error("Failed to update discord presence ({})", static_cast<int>(aResult));
                        });
                }
                result = Core->run_callbacks(Core);
            }
            if (result != DiscordResult_Ok)
                break;

            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }

        Active.store(false, std::memory_order_relaxed);
        const std::lock_guard lock(SdkMutex);
        OverlayEnabled = false;
        User = nullptr;
        Activity = nullptr;
        Overlay = nullptr;
        Core->destroy(Core);
        Core = nullptr;
        FreeLibrary(Module);
        Module = nullptr;
    }

    std::atomic<bool> Active{false};
    std::atomic<bool> StopRequested{false};
    std::atomic<uint64_t> UserId{0};

    std::mutex ActivityMutex;
    std::optional<DiscordActivity> PendingActivity;

    // Protect the optional render-thread overlay calls while pumping the SDK.
    std::mutex SdkMutex;
    bool OverlayEnabled = false;
    HMODULE Module = nullptr;
    DiscordActivity PublishedActivity{};
    IDiscordCore* Core = nullptr;
    IDiscordUserManager* User = nullptr;
    IDiscordActivityManager* Activity = nullptr;
    IDiscordOverlayManager* Overlay = nullptr;
};

IDiscordUserEvents DiscordService::s_mUserEvents = {DiscordService::OnUserUpdate};

DiscordService::DiscordService(entt::dispatcher& aDispatcher)
    : m_runtime(std::make_shared<Runtime>())
{
    // initialize persistant rich presence data
    m_ActivityState.instance = false;
    m_ActivityState.type = EDiscordActivityType::DiscordActivityType_Playing;

    strcpy_s(m_ActivityState.details, "Loading");
    strcpy_s(m_ActivityState.assets.large_image, "logo");

    m_cellChangeConnection = aDispatcher.sink<LocationChangeEvent>().connect<&DiscordService::OnLocationChangeEvent>(this);

#if DISCORD_OVERLAY_ENABLE
    auto& d3d11 = TiltedPhoques::D3D11Hook::Get();
    const std::weak_ptr<Runtime> weakRuntime = m_runtime;
    d3d11.OnCreate.Connect([weakRuntime](IDXGISwapChain*)
    {
        if (const auto runtime = weakRuntime.lock())
        {
            const std::lock_guard lock(runtime->SdkMutex);
            if (runtime->Overlay)
            {
                runtime->Overlay->is_enabled(runtime->Overlay, &runtime->OverlayEnabled);
                runtime->Overlay->set_locked(runtime->Overlay, false, nullptr, nullptr);
            }
        }
    });
    d3d11.OnPresent.Connect([weakRuntime](IDXGISwapChain*)
    {
        if (const auto runtime = weakRuntime.lock())
        {
            const std::lock_guard lock(runtime->SdkMutex);
            if (runtime->Overlay && runtime->OverlayEnabled)
                runtime->Overlay->on_present(runtime->Overlay);
        }
    });
#endif
}

DiscordService::~DiscordService()
{
    // The callback loop owns its state and can unwind without entering a destroyed service.
    m_runtime->StopRequested.store(true, std::memory_order_relaxed);
}

uint64_t DiscordService::GetUserId() const noexcept
{
    return m_runtime->UserId.load(std::memory_order_relaxed);
}

void DiscordService::OnUserUpdate(void* userp)
{
    auto* pRuntime = static_cast<Runtime*>(userp);
    auto* pUserManager = pRuntime->User;
    if (!pUserManager)
        return;

    // The game thread may authenticate while the SDK is filling this result.
    DiscordUser user{};
    if (pUserManager->get_current_user(pUserManager, &user) == DiscordResult_Ok)
        pRuntime->UserId.store(static_cast<uint64_t>(user.id), std::memory_order_relaxed);
}

void DiscordService::OnLocationChangeEvent() noexcept
{
    auto* pPlayer = PlayerCharacter::Get();

    // we'll disable this inbuilt location tracker
    // in case the user requests a custom discord presence
    if (!m_bCustomPresence && pPlayer)
    {
        // auto *pLocation = pPlayer->GetCurrentLocation();
        auto* pLocation = pPlayer->locationForm;
        auto* pWorldspace = pPlayer->GetWorldSpace();
        bool updateTimestamp = false;

        if (pLocation)
            strncpy_s(m_ActivityState.details, pLocation->GetName(), sizeof(DiscordActivity::details));

        if (pWorldspace)
        {
            if (pWorldspace->fullName.value.data)
                strncpy_s(m_ActivityState.state, pWorldspace->fullName.value.AsAscii(), sizeof(DiscordActivity::state));

            if (m_lastWorldspaceId != pWorldspace->formID)
            {
                updateTimestamp = true;
                m_lastWorldspaceId = pWorldspace->formID;
            }
        }

        UpdatePresence(updateTimestamp);
    }
}

void DiscordService::UpdatePresence(bool newTimeStamp)
{
    if (!m_runtime->Active.load(std::memory_order_relaxed))
        return;

    if (newTimeStamp)
        m_ActivityState.timestamps.start = time(nullptr);

    m_runtime->PublishActivity(m_ActivityState);
}

void DiscordService::WndProcHandler(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    // this is a hack to force the auxiliary discord msg loop thread
    // to quit in a timely manner
    if (msg == WM_QUIT)
    {
        m_runtime->StopRequested.store(true, std::memory_order_relaxed);
        return;
    }

#if DISCORD_OVERLAY_ENABLE
    const std::lock_guard lock(m_runtime->SdkMutex);
    const auto* cpOverlay = m_runtime->Overlay;
    if (!m_runtime->OverlayEnabled || !cpOverlay)
        return;

    switch (msg)
    {
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    {
        bool down = ((msg == WM_KEYDOWN) || (msg == WM_SYSKEYDOWN));
        if (down && wParam == VK_F6)
        {
            m_runtime->Overlay->set_locked(m_runtime->Overlay, false, nullptr, [](void*, EDiscordResult result) { spdlog::info("unlocking discord overlay ({})", static_cast<int>(result)); });
        }

        /*  if (wParam < 256)
              m_pOverlayMgr->key_event(m_pOverlayMgr, down, reinterpret_cast<const char *>(wParam),
                                       EDiscordKeyVariant::DiscordKeyVariant_Normal);*/
        break;
    }
    default: return;
    }
#endif
}

bool DiscordService::Init()
{
    auto dllPath = TiltedPhoques::GetPath().wstring() + L"\\discord_game_sdk.dll";

    // as we make the game sdk optional we need to dynamiclly resolve the export
    HMODULE pHandle = LoadLibraryW(dllPath.c_str());
    if (!pHandle)
        return false;

    auto* f_pDiscordCreate = (decltype(&DiscordCreate))(GetProcAddress(pHandle, "DiscordCreate"));

    if (!f_pDiscordCreate)
    {
        FreeLibrary(pHandle);
        return false;
    }

    DiscordCreateParams params{};
    DiscordCreateParamsSetDefault(&params); // initialize version fields

    params.client_id = 739600151277994076; //"Skyrim Together"

    params.flags = DiscordCreateFlags_NoRequireDiscord;
    params.event_data = m_runtime.get();
    params.user_events = &s_mUserEvents;
    IDiscordCore* pCore = nullptr;
    const auto cResult = f_pDiscordCreate(DISCORD_VERSION, &params, &pCore);

    if (cResult != DiscordResult_Ok || !pCore)
    {
        spdlog::error("Failed to create Discord instance ({})", static_cast<int>(cResult));
        FreeLibrary(pHandle);
        return false;
    }

#if 0
    pCore->set_log_hook(pCore, EDiscordLogLevel::DiscordLogLevel_Debug, m_runtime.get(),
        [](void *, EDiscordLogLevel, const char *msg) { std::printf("NEW DISCORD MSG : %s\n", msg);
                          });
#endif

    auto* pUserMgr = pCore->get_user_manager(pCore);
    auto* pActivity = pCore->get_activity_manager(pCore);
    auto* pAppMgr = pCore->get_application_manager(pCore);
    auto* pOverlayMgr = pCore->get_overlay_manager(pCore);

    if (!pUserMgr || !pActivity || !pAppMgr || !pOverlayMgr)
    {
        pCore->destroy(pCore);
        FreeLibrary(pHandle);
        return false;
    }

    {
        const std::lock_guard lock(m_runtime->SdkMutex);
        m_runtime->Module = pHandle;
        m_runtime->Core = pCore;
        m_runtime->User = pUserMgr;
        m_runtime->Activity = pActivity;
        m_runtime->Overlay = pOverlayMgr;
    }

    m_ActivityState.application_id = params.client_id;
    m_runtime->Active.store(true, std::memory_order_relaxed);
    UpdatePresence(true);

    // Keep the early callback cadence without accessing the SDK from the game update.
    std::thread([runtime = m_runtime]() { runtime->Pump(); }).detach();

    return true;
}

void DiscordService::Update()
{
}
