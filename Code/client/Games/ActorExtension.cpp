#include <TiltedOnlinePCH.h>

#include <Games/ActorExtension.h>
#include <LatestActionCache.h>

#include <atomic>

namespace
{
ActorRuntime::LatestActionCache s_latestActions;
constinit std::atomic<uint64_t> s_nextInstanceId{1};
} // namespace

ActorExtension::ActorExtension() noexcept
    : m_instanceId(s_nextInstanceId.fetch_add(1, std::memory_order_relaxed))
{
}

bool ActorExtension::IsRemote() const noexcept
{
    return onlineFlags & kRemote;
}

bool ActorExtension::IsLocal() const noexcept
{
    return !IsRemote();
}

bool ActorExtension::IsPlayer() const noexcept
{
    return onlineFlags & kPlayer;
}

bool ActorExtension::IsRemotePlayer() const noexcept
{
    return IsRemote() && IsPlayer();
}

bool ActorExtension::IsLocalPlayer() const noexcept
{
    return IsLocal() && IsPlayer();
}

void ActorExtension::SetRemote(bool aSet) noexcept
{
    if (aSet)
        onlineFlags |= kRemote;
    else
        onlineFlags &= ~kRemote;
}

void ActorExtension::SetPlayer(bool aSet) noexcept
{
    if (aSet)
        onlineFlags |= kPlayer;
    else
        onlineFlags &= ~kPlayer;
}

namespace ActorLatestAction
{
void Store(const uint32_t aFormId, const ActionEvent& acAction) noexcept
{
    s_latestActions.Store(aFormId, acAction);
}

bool TryGet(const uint32_t aFormId, ActionEvent& aOutAction) noexcept
{
    return s_latestActions.TryGet(aFormId, aOutAction);
}

void Erase(const uint32_t aFormId) noexcept
{
    s_latestActions.Erase(aFormId);
}

void Clear() noexcept
{
    s_latestActions.Clear();
}
} // namespace ActorLatestAction
