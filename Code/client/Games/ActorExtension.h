#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

struct ActionEvent;

struct ActorExtension
{
    enum
    {
        kRemote = 1 << 0,
        kPlayer = 1 << 1,
    };

    enum class ReconciliationStage
    {
        None,
        WaitingForDisable,
        WaitingFor3D
    };

    bool IsRemote() const noexcept;
    bool IsLocal() const noexcept;
    bool IsPlayer() const noexcept;
    bool IsRemotePlayer() const noexcept;
    bool IsLocalPlayer() const noexcept;
    void SetRemote(bool aSet) noexcept;
    void SetPlayer(bool aSet) noexcept;

    size_t GraphDescriptorHash = 0;
    uint64_t GraphDescriptorProjectKey = 0;

    // TODO: atomic? bool instead? maybe simplify to `IsReenabling()` ?
    // Protects discovery while rebuilding a leveled NPC.
    ReconciliationStage Reconciliation{ReconciliationStage::None};

private:
    uint32_t onlineFlags{0};
};

// ActorExtension is placement-constructed in HookFormAllocate and never runs a destructor hook while
// speculative destructor hook 37175 remains disabled; keeping it trivially destructible guarantees
// zero leaked heap allocations across actor churn.
static_assert(std::is_trivially_destructible_v<ActorExtension>, "ActorExtension must remain trivially destructible");

namespace ActorLatestAction
{
void Store(uint32_t aFormId, const ActionEvent& acAction) noexcept;
bool TryGet(uint32_t aFormId, ActionEvent& aOutAction) noexcept;
void Erase(uint32_t aFormId) noexcept;
void Clear() noexcept;
} // namespace ActorLatestAction
