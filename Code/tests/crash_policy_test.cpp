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

TEST_CASE("CrashPolicy CrashCaptureGate recovers after first-chance SEH, bounds storms, and preserves unhandled capture", "[crash.policy]")
{
    CrashPolicy::CrashCaptureGate gate;
    const CrashPolicy::FaultIdentity fault1{0x1000, CrashPolicy::kExceptionAccessViolation, 0x2000};

    // First-chance VEH capture acquires and releases on exit so subsequent crashes are not blinded.
    CHECK(gate.TryEnter(10, fault1, 1000, false) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(gate.TryEnter(10, fault1, 1000, false) == CrashPolicy::ClaimOutcome::ReentrantSameThread);
    CHECK(gate.TryEnter(20, fault1, 1000, false) == CrashPolicy::ClaimOutcome::ConcurrentOtherThread);
    CHECK(gate.Leave(10));
    CHECK(gate.ActiveThread() == 0);

    // Same crash flowing from VEH into UEF is deduplicated instead of writing a second dump.
    CHECK(gate.TryEnter(10, fault1, 1005, true) == CrashPolicy::ClaimOutcome::AlreadyCaptured);
    CHECK(gate.ActiveThread() == 0);

    // Rapid burst of handled first-chance exceptions is throttled by cooldown.
    const CrashPolicy::FaultIdentity fault2{0x1100, CrashPolicy::kExceptionAccessViolation, 0x2100};
    CHECK(gate.TryEnter(10, fault2, 1500, false) == CrashPolicy::ClaimOutcome::CooldownActive);

    // After cooldown, subsequent first-chance faults consume up to kMaxFirstChanceVehCaptures.
    CHECK(gate.TryEnter(10, fault2, 4000, false) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(gate.Leave(10));
    const CrashPolicy::FaultIdentity fault3{0x1200, CrashPolicy::kExceptionAccessViolation, 0x2200};
    CHECK(gate.TryEnter(10, fault3, 7000, false) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(gate.Leave(10));

    // Once VEH budget is exhausted, further first-chance faults do not spam dumps...
    const CrashPolicy::FaultIdentity fault4{0x1300, CrashPolicy::kExceptionAccessViolation, 0x2300};
    CHECK(gate.TryEnter(10, fault4, 10000, false) == CrashPolicy::ClaimOutcome::BudgetExhausted);

    // ...yet a genuine UNHANDLED crash reaching UEF still acquires capture!
    CHECK(gate.TryEnter(10, fault4, 10001, true) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(gate.Leave(10));
}

TEST_CASE("CrashPolicy CrashCaptureGate MarkRecovered restores budget when external handler continues execution", "[crash.policy]")
{
    CrashPolicy::CrashCaptureGate gate;
    const CrashPolicy::FaultIdentity fault{0x3000, CrashPolicy::kExceptionAccessViolation, 0x4000};

    CHECK(gate.TryEnter(10, fault, 1000, false) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(gate.VehCaptureCount() == 1);
    gate.MarkRecovered(true);
    CHECK(gate.Leave(10));
    CHECK(gate.VehCaptureCount() == 0);

    // Same address faulting later as unhandled is NOT falsely deduplicated after recovery.
    CHECK(gate.TryEnter(10, fault, 1050, true) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(gate.Leave(10));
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

namespace
{
CrashPolicy::CrashCaptureGate s_gateVehTest;
std::atomic<int> s_gateVehEntered{0};

LONG WINAPI TestFirstChanceGateVeh(PEXCEPTION_POINTERS apInfo)
{
    if (!apInfo || !apInfo->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;
    const DWORD cCode = apInfo->ExceptionRecord->ExceptionCode;
    if (!CrashPolicy::IsFatalCrashExceptionCode(cCode))
        return EXCEPTION_CONTINUE_SEARCH;

    const CrashPolicy::FaultIdentity cFault{
        reinterpret_cast<uintptr_t>(apInfo->ExceptionRecord),
        static_cast<uint32_t>(cCode),
        reinterpret_cast<uintptr_t>(apInfo->ExceptionRecord->ExceptionAddress),
    };
    const DWORD cTid = GetCurrentThreadId();
    if (s_gateVehTest.TryEnter(cTid, cFault, GetTickCount64() + static_cast<uint64_t>(s_gateVehEntered.load()) * 5000ull, false) != CrashPolicy::ClaimOutcome::Acquired)
        return EXCEPTION_CONTINUE_SEARCH;

    s_gateVehEntered.fetch_add(1, std::memory_order_relaxed);
    s_gateVehTest.Leave(cTid);
    return EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

TEST_CASE("CrashPolicy tail VEH recovers from handled first-chance SEH and never blinds subsequent crashes", "[crash.policy]")
{
    s_gateVehEntered.store(0);
    PVOID hVeh = AddVectoredExceptionHandler(0, &TestFirstChanceGateVeh);
    REQUIRE(hVeh != nullptr);

    // Trigger 4 handled first-chance faults: VEH captures up to kMaxFirstChanceVehCaptures (3), then stops spamming.
    for (int i = 0; i < 4; ++i)
        RaiseAndCatch(CrashPolicy::kExceptionPrivInstruction);

    CHECK(s_gateVehEntered.load() == static_cast<int>(CrashPolicy::kMaxFirstChanceVehCaptures));
    CHECK(s_gateVehTest.ActiveThread() == 0);

    // Even after VEH budget is exhausted, an unhandled UEF capture still succeeds cleanly.
    const CrashPolicy::FaultIdentity finalFault{0x9999, CrashPolicy::kExceptionPrivInstruction, 0xABCD};
    CHECK(s_gateVehTest.TryEnter(GetCurrentThreadId(), finalFault, GetTickCount64(), true) == CrashPolicy::ClaimOutcome::Acquired);
    CHECK(s_gateVehTest.Leave(GetCurrentThreadId()));

    CHECK(RemoveVectoredExceptionHandler(hVeh) != 0);
}
#endif
