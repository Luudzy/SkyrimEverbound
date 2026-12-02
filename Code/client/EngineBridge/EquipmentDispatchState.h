#pragma once

#include <atomic>
#include <cstdint>
#include <memory>

namespace EngineBridge
{
class EquipmentDispatchState
{
public:
    [[nodiscard]] bool IsAlive() const noexcept { return m_alive.load(std::memory_order_acquire); }
    void Close() noexcept { m_alive.store(false, std::memory_order_release); }

    // The callback's last copy releases the slot even if the queue never invokes it.
    static std::shared_ptr<EquipmentDispatchState> TryReserve(
        const std::shared_ptr<EquipmentDispatchState>& acState, uint32_t aLimit) noexcept
    {
        uint32_t pending = acState->m_pending.load(std::memory_order_relaxed);
        while (pending < aLimit)
        {
            if (acState->m_pending.compare_exchange_weak(pending, pending + 1, std::memory_order_relaxed))
            {
                return {acState.get(), [state = acState](EquipmentDispatchState*) noexcept {
                            state->m_pending.fetch_sub(1, std::memory_order_relaxed);
                        }};
            }
        }
        return {};
    }

private:
    std::atomic<bool> m_alive{true};
    std::atomic<uint32_t> m_pending{0};
};
}
