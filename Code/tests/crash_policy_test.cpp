// Priority 6: CrashHandler wait-free claim, fatal exception classification, reentrancy and concurrency tests.
#include <catch2/catch.hpp>

#include <CrashPolicy.h>

#include <atomic>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#endif

TEST_CASE("CrashPolicy classifies fatal hardware/memory crashes and ignores non-fatal C++ / debug exceptions", "[crash.policy]")
{
    CHECK(CrashPolicy::IsFatalCrashExceptionCode(CrashPolicy::kExceptionAccessViolation));
    CHECK(CrashPolicy::IsFatalCrashExceptionCode(CrashPolicy::kExceptionStackOverflow));
    CHECK(CrashPolicy::IsFatalCrashExceptionCode(CrashPolicy::kExceptionIllegalInstruction));
    CHECK(CrashPolicy::IsFatalCrashExceptionCode(CrashPolicy::kStatusHeapCorruption));
    CHECK(CrashPolicy::IsFatalCrashExceptionCode(CrashPolicy::kStatusStackBufferOverrun));

    // C++ EH, MSVC SetThreadName, OutputDebugString, breakpoint: must never trigger crash dump or lock.
    CHECK_FALSE(CrashPolicy::IsFatalCrashExceptionCode(0xE06D7363u));
    CHECK_FALSE(CrashPolicy::IsFatalCrashExceptionCode(0x406D1388u));
    CHECK_FALSE(CrashPolicy::IsFatalCrashExceptionCode(0x40010006u));
    CHECK_FALSE(CrashPolicy::IsFatalCrashExceptionCode(0x80000003u));
}

TEST_CASE("CrashPolicy WaitFreeCrashClaim distinguishes reentrant and concurrent faults without blocking", "[crash.policy]")
{
    CrashPolicy::WaitFreeCrashClaim claim;
    CHECK(claim.TryClaim(101) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(claim.TryClaim(101) == CrashPolicy::ClaimOutcome::ReentrantSameThread);
    CHECK(claim.TryClaim(202) == CrashPolicy::ClaimOutcome::ConcurrentOtherThread);

    // Another thread cannot release the owner's claim.
    CHECK_FALSE(claim.Release(202));
    CHECK(claim.OwnerThread() == 101);

    // Releasing by the owner (e.g. external filter returned EXCEPTION_CONTINUE_EXECUTION) allows future capture.
    CHECK(claim.Release(101));
    CHECK(claim.OwnerThread() == 0);
    CHECK(claim.TryClaim(202) == CrashPolicy::ClaimOutcome::Acquired);
}

TEST_CASE("CrashPolicy WaitFreeCrashClaim picks exactly one winner under concurrent multi-thread faults", "[crash.policy]")
{
    CrashPolicy::WaitFreeCrashClaim claim;
    constexpr int kThreads = 8;
    std::atomic<int> start{0};
    std::atomic<int> winners{0};
    std::atomic<int> concurrent{0};

    std::vector<std::thread> threads;
    threads.reserve(kThreads);
    for (int i = 0; i < kThreads; ++i)
    {
        threads.emplace_back([&, tid = static_cast<uint32_t>(i + 10)]() {
            while (start.load(std::memory_order_acquire) == 0)
                std::this_thread::yield();
            const auto outcome = claim.TryClaim(tid);
            if (outcome == CrashPolicy::ClaimOutcome::Acquired)
                winners.fetch_add(1, std::memory_order_relaxed);
            else if (outcome == CrashPolicy::ClaimOutcome::ConcurrentOtherThread)
                concurrent.fetch_add(1, std::memory_order_relaxed);
        });
    }

    start.store(1, std::memory_order_release);
    for (auto& t : threads)
        t.join();

    CHECK(winners.load() == 1);
    CHECK(concurrent.load() == kThreads - 1);
}

#if defined(_WIN32)
namespace
{
CrashPolicy::WaitFreeCrashClaim s_vehTestClaim;
std::atomic<int> s_vehNonFatalIgnored{0};
std::atomic<int> s_vehReentrantSeen{0};

void RaiseAndCatch(const DWORD aCode) noexcept
{
    __try
    {
        RaiseException(aCode, 0, 0, nullptr);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

LONG WINAPI TestReentrantVeh(PEXCEPTION_POINTERS apInfo)
{
    if (!apInfo || !apInfo->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;

    const DWORD code = apInfo->ExceptionRecord->ExceptionCode;
    if (!CrashPolicy::IsFatalCrashExceptionCode(code))
    {
        s_vehNonFatalIgnored.fetch_add(1, std::memory_order_relaxed);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const auto outcome = s_vehTestClaim.TryClaim(GetCurrentThreadId());
    if (outcome == CrashPolicy::ClaimOutcome::ReentrantSameThread)
    {
        s_vehReentrantSeen.fetch_add(1, std::memory_order_relaxed);
        return EXCEPTION_CONTINUE_SEARCH;
    }
    if (outcome != CrashPolicy::ClaimOutcome::Acquired)
        return EXCEPTION_CONTINUE_SEARCH;

    // Simulate a nested exception while handling a crash: wait-free claim must reenter cleanly without deadlocking.
    // Use kExceptionPrivInstruction (fatal in CrashPolicy, not hijacked by Catch2's own VEH) so __except catches it.
    RaiseAndCatch(CrashPolicy::kExceptionPrivInstruction);

    s_vehTestClaim.Release(GetCurrentThreadId());
    return EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

TEST_CASE("CrashPolicy VEH handles nested reentrant faults and deregisters cleanly", "[crash.policy]")
{
    s_vehNonFatalIgnored.store(0);
    s_vehReentrantSeen.store(0);
    PVOID hVeh = AddVectoredExceptionHandler(1, &TestReentrantVeh);
    REQUIRE(hVeh != nullptr);

    // 1. Non-fatal software exception is ignored without claiming.
    RaiseAndCatch(0x406D1388u);
    CHECK(s_vehNonFatalIgnored.load() >= 1);
    CHECK(s_vehTestClaim.OwnerThread() == 0);

    // 2. Fatal exception that triggers a nested fatal exception does not deadlock and records reentrancy.
    RaiseAndCatch(CrashPolicy::kExceptionPrivInstruction);
    CHECK(s_vehReentrantSeen.load() == 1);
    CHECK(s_vehTestClaim.OwnerThread() == 0);

    // 3. Deregistration succeeds.
    CHECK(RemoveVectoredExceptionHandler(hVeh) != 0);
}
#endif
