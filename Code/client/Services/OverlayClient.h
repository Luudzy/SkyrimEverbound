#pragma once

#include "OverlayClient.hpp"
#include <Services/OverlayCommandRouting.h>

#include <array>
#include <memory>
#include <string>

struct World;

namespace TiltedPhoques
{
struct OverlayRenderHandler;
}

/**
 * @brief Renders the UI overlay.
 *
 * UI events arrive on CEF's UI thread. OnProcessMessageReceived only copies their arguments and queues the command to
 * the game thread (see OverlayCommandRouting.h, AUD-MEM-03).
 */
struct OverlayClient : TiltedPhoques::OverlayClient
{
    OverlayClient(World& aWorld, std::shared_ptr<OverlayCommands::Ingress> apIngress,
                  TiltedPhoques::OverlayRenderHandler* apHandler);
    virtual ~OverlayClient() noexcept;
    void ClearConnectRequest() noexcept;

    bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefProcessId source_process, CefRefPtr<CefProcessMessage> message) override;

    TP_NOCOPYMOVE(OverlayClient);

private:
    // Arguments of a UI event, copied on the CEF thread.
    struct CommandArguments
    {
        std::array<int, OverlayCommands::kMaxArguments> Ints{};
        std::array<std::string, OverlayCommands::kMaxArguments> Strings{};
        std::string ConnectRequest;
    };

    // Game thread only.
    void ExecuteCommand(const std::string& acName, const CommandArguments& acArguments,
                        const CefRefPtr<CefFrame>& acpReplyFrame) noexcept;
    bool ProcessConnectMessage(const CommandArguments& acArguments);
    void ProcessRevealPlayersMessage();
    void ProcessChatMessage(const CommandArguments& acArguments);
    void ProcessSetTimeCommand(const CommandArguments& acArguments);
    void ProcessTeleportMessage(const CommandArguments& acArguments);
    void ProcessToggleDebugUI();
    void SetUIVisible(bool aVisible) noexcept;

    // CEF thread: touches no game state.
    void ProcessOpenPlayGuide();

    std::string m_connectRequest;
    World& m_world;
    std::shared_ptr<OverlayCommands::Ingress> m_pIngress;
};
