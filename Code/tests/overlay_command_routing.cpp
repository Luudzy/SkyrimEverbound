// AUD-MEM-03: every overlay UI command that touches game state runs on the game thread.
#include <catch2/catch.hpp>

#include <client/Services/OverlayCommandRouting.h>
#include <DeferredTaskQueue.h>

#include <functional>
#include <set>
#include <string>

namespace
{
struct TestRunner : DeferredTaskQueue
{
    using DeferredTaskQueue::DeferredTaskQueue;

    bool Queue(std::function<void()> aTask) { return Enqueue(std::move(aTask)); }
    bool QueueForSession(uint64_t aSession, std::function<void()> aTask)
    {
        return EnqueueForSession(aSession, std::move(aTask));
    }
};
}

using OverlayCommands::Admit;
using OverlayCommands::Find;
using OverlayCommands::Thread;

TEST_CASE("Overlay commands preserve their game-session scope", "[overlay.thread]")
{
    for (const char* pName : {"disconnect", "revealPlayers", "sendMessage", "setTime", "launchParty", "leaveParty",
                              "createPartyInvite", "acceptPartyInvite", "kickPartyMember", "changePartyLeader",
                              "teleportToPlayer"})
    {
        INFO(pName);
        REQUIRE(Find(pName));
        CHECK(Find(pName)->Where == Thread::Session);
    }

    REQUIRE(Find("connect"));
    CHECK(Find("connect")->Where == Thread::Game);
    REQUIRE(Find("toggleDebugUI"));
    CHECK(Find("toggleDebugUI")->Where == Thread::Game);
}

TEST_CASE("Only commands without game state run on the CEF thread", "[overlay.thread]")
{
    size_t inlineCount = 0;
    for (const auto& route : OverlayCommands::kRoutes)
    {
        if (route.Where == Thread::CefInline)
        {
            ++inlineCount;
            CHECK(route.Name == "openPlayGuide");
        }
    }
    REQUIRE(inlineCount == 1);
}

TEST_CASE("Overlay command table has no duplicates and rejects unknown names", "[overlay.thread]")
{
    std::set<std::string> names;
    for (const auto& route : OverlayCommands::kRoutes)
        REQUIRE(names.insert(std::string(route.Name)).second);

    REQUIRE_FALSE(Find(""));
    REQUIRE_FALSE(Find("revealplayers"));
    REQUIRE_FALSE(Find("unknownCommand"));
}

TEST_CASE("Overlay ingress cannot submit work after teardown begins", "[overlay.thread]")
{
    OverlayCommands::Ingress ingress;
    size_t accesses = 0;
    CHECK(ingress.WhileOpen([&]()
    {
        CHECK(ingress.WhileOpen([&]() { ++accesses; }));
    }));

    ingress.Close();

    CHECK_FALSE(ingress.WhileOpen([&]() { ++accesses; }));
    CHECK(accesses == 1);
}

TEST_CASE("Overlay session admission rejects stale events and saturating work", "[overlay.thread]")
{
    TestRunner runner(1);
    OverlayCommands::Ingress ingress;
    const auto cRoute = Find("leaveParty");
    REQUIRE(cRoute);
    REQUIRE(cRoute->Where == Thread::Session);

    uint64_t original = 0;
    REQUIRE(ingress.WhileOpen([&]() { original = runner.GetSessionGeneration(); }));
    size_t originalCalls = 0;
    bool queued = false;
    REQUIRE(ingress.WhileOpen([&]() { queued = Admit(cRoute->Where, runner, original, [&]() { ++originalCalls; }); }));
    REQUIRE(queued);

    runner.CancelSession();
    const uint64_t current = runner.GetSessionGeneration();
    REQUIRE(current != original);
    REQUIRE(ingress.WhileOpen([&]() { queued = Admit(cRoute->Where, runner, original, [&]() { ++originalCalls; }); }));
    CHECK_FALSE(queued);

    size_t currentCalls = 0;
    REQUIRE(ingress.WhileOpen([&]() { queued = Admit(cRoute->Where, runner, current, [&]() { ++currentCalls; }); }));
    REQUIRE(queued);
    REQUIRE(ingress.WhileOpen([&]() { queued = Admit(cRoute->Where, runner, current, [&]() { ++currentCalls; }); }));
    CHECK_FALSE(queued);

    CHECK(runner.Drain().Executed == 1);
    CHECK(originalCalls == 0);
    CHECK(currentCalls == 1);
}

TEST_CASE("Overlay rejects first delivery of a renderer action from the last session", "[overlay.thread]")
{
    TestRunner runner;
    const auto cRoute = Find("teleportToPlayer");
    REQUIRE(cRoute);
    REQUIRE(cRoute->PayloadSize == 1);

    const std::string cBeforeReconnect = std::to_string(runner.GetSessionGeneration());
    runner.CancelSession();
    const uint64_t cCurrentSession = runner.GetSessionGeneration();
    constexpr int cReusedPlayerId = 17;
    int target = 0;

    auto receive = [&](std::string_view aStamp)
    {
        if (!OverlayCommands::MatchesSession(aStamp, cCurrentSession))
            return false;

        return Admit(cRoute->Where, runner, cCurrentSession, [&]() { target = cReusedPlayerId; });
    };

    CHECK_FALSE(receive(cBeforeReconnect));
    CHECK_FALSE(receive(""));
    CHECK(runner.Drain().Executed == 0);
    CHECK(target == 0);

    CHECK(receive(std::to_string(cCurrentSession)));
    CHECK(runner.Drain().Executed == 1);
    CHECK(target == cReusedPlayerId);
}

TEST_CASE("Overlay cancels the same connect request after acceptance", "[overlay.thread]")
{
    TestRunner runner;
    const auto cRoute = Find("disconnect");
    REQUIRE(cRoute);
    REQUIRE(cRoute->Where == Thread::Session);
    const uint64_t cSession = runner.GetSessionGeneration();
    constexpr std::string_view cFirstRequest = "00112233445566778899001122334455";
    constexpr std::string_view cNextRequest = "aabbccddeeffaabbccddeeffaabbccdd";
    std::string_view activeRequest = cFirstRequest;
    bool authenticated = false;
    int cancellations = 0;
    bool cancelledAuthenticated = false;

    auto cancelRequest = [&](std::string_view aRequest)
    {
        return Admit(cRoute->Where, runner, cSession, [&, aRequest]()
        {
            if (OverlayCommands::MatchesConnectRequest(aRequest, activeRequest))
            {
                ++cancellations;
                cancelledAuthenticated = authenticated;
            }
        });
    };

    REQUIRE(cancelRequest(cFirstRequest));
    authenticated = true;

    CHECK(runner.Drain().Executed == 1);
    CHECK(cancellations == 1);

    CHECK(cancelledAuthenticated);
    activeRequest = cNextRequest;
    REQUIRE(cancelRequest(cFirstRequest));
    REQUIRE(cancelRequest(""));
    REQUIRE(cancelRequest("short"));
    CHECK(runner.Drain().Executed == 3);
    CHECK(cancellations == 1);
}
