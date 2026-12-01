#pragma once

// Actor binding model: session, entity, ownership epoch and local binding generation as INDEPENDENT identities, plus
// per-operation readiness prerequisites and revalidation tickets (ledger: "Advanced Actor Runtime", P0).
//
// Pure and deterministic (no engine calls), so the rules can be tested and fault-injected offline. It does not replace the
// ECS components; it states the contract the client should enforce around asynchronous or reentrant native operations:
//  - capture a Ticket when an operation is queued (never a raw Actor pointer);
//  - call Validate() before the native call and again after any call that can re-enter the game;
//  - a rebinding, an ownership change, a reconnect or an invalidation makes older tickets stale.
//
// The readiness prerequisites below are PROPOSED gates derived from existing client guards (for example AnimationSystem
// already waits for the animation graph before ForceAction). They are not verified engine contracts; each one must be
// confirmed natively before it is relied on for correctness.

#include <cstdint>
#include <map>
#include <optional>

namespace ActorBindings
{
enum Readiness : uint32_t
{
    kNone = 0,
    kLogicalEntity = 1u << 0,   // the server entity exists and is known to this client
    kLocalBinding = 1u << 1,    // a local engine reference is bound to it
    kHas3D = 1u << 2,           // loaded 3D is attached
    kAnimationGraph = 1u << 3,  // the animation graph accepts events
    kPhysics = 1u << 4          // the physics controller is attached
};

enum class Operation : uint32_t
{
    ForceAction,
    Kill,
    Resurrect,
    SetInventory,
    MoveTo,
    ApplyDeathState,
    Destroy
};

// Proposed prerequisites (see the file comment).
inline constexpr uint32_t Prerequisites(const Operation aOperation) noexcept
{
    switch (aOperation)
    {
    case Operation::ForceAction:
        return kLocalBinding | kHas3D | kAnimationGraph;
    case Operation::Kill:
    case Operation::Resurrect:
    case Operation::ApplyDeathState:
    case Operation::SetInventory:
    case Operation::MoveTo:
    case Operation::Destroy:
        return kLocalBinding;
    }
    return kLocalBinding;
}

struct Ticket
{
    uint32_t Session = 0;
    uint32_t EntityId = 0;
    uint32_t OwnershipEpoch = 0;
    uint32_t BindingGeneration = 0;
};

enum class Verdict
{
    Ok,
    StaleSession,    // reconnected since the ticket was taken
    UnknownEntity,   // never bound or already invalidated
    StaleBinding,    // the local reference was rebound or invalidated
    StaleEpoch,      // ownership changed
    NotReady,        // a prerequisite of the operation is missing (see MissingFor)
    DeadActor        // operation would act on a corpse in a way a corpse cannot take
};

class Registry
{
  public:
    uint32_t Session() const noexcept { return m_session; }

    // A new connection: every binding of the previous one is void, tickets of the old session are stale.
    void Reconnect() noexcept
    {
        ++m_session;
        m_bindings.clear();
    }

    // Binds (or rebinds) a local reference to a server entity. Every call yields a NEW binding generation, so repeated
    // assignment of the same entity cannot be confused with the previous one.
    uint32_t Bind(const uint32_t aEntityId, const uint32_t aFormId, const uint32_t aOwnershipEpoch) noexcept
    {
        Binding& binding = m_bindings[aEntityId];
        binding.FormId = aFormId;
        binding.OwnershipEpoch = aOwnershipEpoch;
        binding.Ready = kLogicalEntity | kLocalBinding;
        binding.Dead = false;
        binding.Generation = ++m_nextGeneration;
        return binding.Generation;
    }

    void SetReady(const uint32_t aEntityId, const uint32_t aMask, const bool aOn = true) noexcept
    {
        if (const auto it = m_bindings.find(aEntityId); it != m_bindings.end())
            it->second.Ready = aOn ? (it->second.Ready | aMask) : (it->second.Ready & ~aMask);
    }

    void SetDead(const uint32_t aEntityId, const bool aDead) noexcept
    {
        if (const auto it = m_bindings.find(aEntityId); it != m_bindings.end())
            it->second.Dead = aDead;
    }

    // An ownership change keeps the binding but voids tickets taken under the old epoch.
    bool ChangeEpoch(const uint32_t aEntityId, const uint32_t aNewEpoch) noexcept
    {
        const auto it = m_bindings.find(aEntityId);
        if (it == m_bindings.end() || aNewEpoch == it->second.OwnershipEpoch)
            return false;
        it->second.OwnershipEpoch = aNewEpoch;
        return true;
    }

    // The engine reference went away (actor removed, cell unloaded): older tickets must never reach it again.
    void Invalidate(const uint32_t aEntityId) noexcept { m_bindings.erase(aEntityId); }

    std::optional<Ticket> Capture(const uint32_t aEntityId) const noexcept
    {
        const auto it = m_bindings.find(aEntityId);
        if (it == m_bindings.end())
            return std::nullopt;
        return Ticket{m_session, aEntityId, it->second.OwnershipEpoch, it->second.Generation};
    }

    Verdict Validate(const Ticket& aTicket, const Operation aOperation) const noexcept
    {
        if (aTicket.Session != m_session)
            return Verdict::StaleSession;
        const auto it = m_bindings.find(aTicket.EntityId);
        if (it == m_bindings.end())
            return Verdict::UnknownEntity;
        if (it->second.Generation != aTicket.BindingGeneration)
            return Verdict::StaleBinding;
        if (it->second.OwnershipEpoch != aTicket.OwnershipEpoch)
            return Verdict::StaleEpoch;
        if ((it->second.Ready & Prerequisites(aOperation)) != Prerequisites(aOperation))
            return Verdict::NotReady;
        if (it->second.Dead && (aOperation == Operation::ForceAction || aOperation == Operation::Resurrect))
            return Verdict::DeadActor;
        return Verdict::Ok;
    }

    uint32_t MissingFor(const uint32_t aEntityId, const Operation aOperation) const noexcept
    {
        const auto it = m_bindings.find(aEntityId);
        const uint32_t have = it == m_bindings.end() ? 0u : it->second.Ready;
        return Prerequisites(aOperation) & ~have;
    }

    // Synchronizes a server entity binding from ECS state: same FormId preserves BindingGeneration and only updates epoch;
    // a new or changed FormId mints a new BindingGeneration; zero FormId or epoch invalidates the binding.
    uint32_t SyncBinding(const uint32_t aEntityId, const uint32_t aFormId, const uint32_t aOwnershipEpoch) noexcept
    {
        if (aFormId == 0 || aOwnershipEpoch == 0)
        {
            Invalidate(aEntityId);
            return 0;
        }

        const auto it = m_bindings.find(aEntityId);
        if (it != m_bindings.end() && it->second.FormId == aFormId)
        {
            it->second.OwnershipEpoch = aOwnershipEpoch;
            return it->second.Generation;
        }

        return Bind(aEntityId, aFormId, aOwnershipEpoch);
    }

    std::optional<uint32_t> FormIdFor(const uint32_t aEntityId) const noexcept
    {
        const auto it = m_bindings.find(aEntityId);
        if (it == m_bindings.end())
            return std::nullopt;
        return it->second.FormId;
    }

    uint32_t GenerationFor(const uint32_t aEntityId) const noexcept
    {
        const auto it = m_bindings.find(aEntityId);
        return it == m_bindings.end() ? 0u : it->second.Generation;
    }

    size_t Size() const noexcept { return m_bindings.size(); }

  private:
    struct Binding
    {
        uint32_t FormId = 0;
        uint32_t OwnershipEpoch = 0;
        uint32_t Generation = 0;
        uint32_t Ready = kNone;
        bool Dead = false;
    };

    uint32_t m_session = 1;
    uint32_t m_nextGeneration = 0;
    std::map<uint32_t, Binding> m_bindings;
};
} // namespace ActorBindings
