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
    ConcurrentOtherThread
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
} // namespace CrashPolicy
