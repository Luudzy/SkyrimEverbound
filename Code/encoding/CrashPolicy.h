#pragma once

#include <atomic>
#include <cstdint>

namespace CrashPolicy
{
inline constexpr uint32_t kExceptionAccessViolation = 0xC0000005u;
inline constexpr uint32_t kExceptionInPageError = 0xC0000006u;
inline constexpr uint32_t kExceptionIllegalInstruction = 0xC000001Du;
inline constexpr uint32_t kExceptionArrayBoundsExceeded = 0xC000008Cu;
inline constexpr uint32_t kExceptionIntDivideByZero = 0xC0000094u;
inline constexpr uint32_t kExceptionPrivInstruction = 0xC0000096u;
inline constexpr uint32_t kExceptionStackOverflow = 0xC00000FDu;
inline constexpr uint32_t kStatusHeapCorruption = 0xC0000374u;
inline constexpr uint32_t kStatusStackBufferOverrun = 0xC0000409u;

inline constexpr uint32_t kMaxRetainedDumps = 3;
inline constexpr uint32_t kMaxFirstChanceVehCaptures = 3;
inline constexpr uint64_t kMinFirstChanceCaptureIntervalMs = 2000;

[[nodiscard]] inline constexpr bool IsFatalCrashExceptionCode(const uint32_t aCode) noexcept
{
    switch (aCode)
    {
    case kExceptionAccessViolation:
    case kExceptionInPageError:
    case kExceptionIllegalInstruction:
    case kExceptionArrayBoundsExceeded:
    case kExceptionIntDivideByZero:
    case kExceptionPrivInstruction:
    case kExceptionStackOverflow:
    case kStatusHeapCorruption:
    case kStatusStackBufferOverrun:
        return true;
    default:
        return false;
    }
}

enum class ClaimOutcome : uint8_t
{
    Acquired,
    ReentrantSameThread,
    ConcurrentOtherThread,
    AlreadyCaptured,
    CooldownActive,
    BudgetExhausted
};

struct FaultIdentity
{
    uintptr_t RecordAddress = 0;
    uint32_t Code = 0;
    uintptr_t FaultAddress = 0;
};

/**
 * @brief Wait-free single-winner crash handler claim. Never blocks or deadlocks on concurrent or reentrant faults.
 */
class WaitFreeCrashClaim
{
public:
    [[nodiscard]] ClaimOutcome TryClaim(const uint32_t aThreadId) noexcept
    {
        const uint32_t cTag = aThreadId != 0 ? aThreadId : 1u;
        uint32_t expected = 0;
        if (m_ownerThread.compare_exchange_strong(expected, cTag, std::memory_order_acq_rel, std::memory_order_acquire))
            return ClaimOutcome::Acquired;
        return expected == cTag ? ClaimOutcome::ReentrantSameThread : ClaimOutcome::ConcurrentOtherThread;
    }

    bool Release(const uint32_t aThreadId) noexcept
    {
        const uint32_t cTag = aThreadId != 0 ? aThreadId : 1u;
        uint32_t expected = cTag;
        return m_ownerThread.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel, std::memory_order_relaxed);
    }

    [[nodiscard]] uint32_t OwnerThread() const noexcept { return m_ownerThread.load(std::memory_order_acquire); }

private:
    std::atomic<uint32_t> m_ownerThread{0};
};

/**
 * @brief Wait-free crash capture gate coordinating first-chance VEH and top-level UEF without blocking.
 *
 * - Blocks reentrant faults on the active thread and concurrent faults on other threads while capture is running.
 * - Releases the active guard on handler exit so a handled first-chance SEH exception never blinds later crashes.
 * - Bounds first-chance VEH captures by count and cooldown to avoid dump storms from handled SEH faults.
 * - Deduplicates a real crash that passes from VEH into UEF, while still allowing UEF to capture even if earlier
 *   handled first-chance exceptions exhausted the VEH budget.
 */
class CrashCaptureGate
{
public:
    [[nodiscard]] ClaimOutcome TryEnter(
        const uint32_t aThreadId, const FaultIdentity& acFault, const uint64_t aNowMs, const bool aIsUnhandled) noexcept
    {
        const auto cClaim = m_activeClaim.TryClaim(aThreadId);
        if (cClaim != ClaimOutcome::Acquired)
            return cClaim;

        if (aIsUnhandled)
        {
            if (acFault.RecordAddress != 0 &&
                m_lastRecordAddress.load(std::memory_order_acquire) == acFault.RecordAddress &&
                m_lastExceptionCode.load(std::memory_order_acquire) == acFault.Code &&
                m_lastFaultAddress.load(std::memory_order_acquire) == acFault.FaultAddress)
            {
                m_activeClaim.Release(aThreadId);
                return ClaimOutcome::AlreadyCaptured;
            }
        }
        else
        {
            const uint32_t cUsed = m_vehCaptures.load(std::memory_order_acquire);
            if (cUsed >= kMaxFirstChanceVehCaptures)
            {
                m_activeClaim.Release(aThreadId);
                return ClaimOutcome::BudgetExhausted;
            }

            if (cUsed > 0)
            {
                const uint64_t cLastMs = m_lastCaptureMs.load(std::memory_order_acquire);
                if (aNowMs >= cLastMs && (aNowMs - cLastMs) < kMinFirstChanceCaptureIntervalMs)
                {
                    m_activeClaim.Release(aThreadId);
                    return ClaimOutcome::CooldownActive;
                }
            }

            m_vehCaptures.store(cUsed + 1, std::memory_order_release);
        }

        m_lastRecordAddress.store(acFault.RecordAddress, std::memory_order_release);
        m_lastExceptionCode.store(acFault.Code, std::memory_order_release);
        m_lastFaultAddress.store(acFault.FaultAddress, std::memory_order_release);
        m_lastCaptureMs.store(aNowMs, std::memory_order_release);
        return ClaimOutcome::Acquired;
    }

    void MarkRecovered(const bool aFromFirstChanceVeh) noexcept
    {
        m_lastRecordAddress.store(0, std::memory_order_release);
        m_lastExceptionCode.store(0, std::memory_order_release);
        m_lastFaultAddress.store(0, std::memory_order_release);
        if (aFromFirstChanceVeh)
        {
            const uint32_t cUsed = m_vehCaptures.load(std::memory_order_acquire);
            if (cUsed > 0)
                m_vehCaptures.store(cUsed - 1, std::memory_order_release);
        }
    }

    bool Leave(const uint32_t aThreadId) noexcept { return m_activeClaim.Release(aThreadId); }

    [[nodiscard]] uint32_t ActiveThread() const noexcept { return m_activeClaim.OwnerThread(); }
    [[nodiscard]] uint32_t VehCaptureCount() const noexcept { return m_vehCaptures.load(std::memory_order_acquire); }

private:
    WaitFreeCrashClaim m_activeClaim;
    std::atomic<uint32_t> m_vehCaptures{0};
    std::atomic<uintptr_t> m_lastRecordAddress{0};
    std::atomic<uint32_t> m_lastExceptionCode{0};
    std::atomic<uintptr_t> m_lastFaultAddress{0};
    std::atomic<uint64_t> m_lastCaptureMs{0};
};
} // namespace CrashPolicy
