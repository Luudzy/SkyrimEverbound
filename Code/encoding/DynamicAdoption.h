#pragma once

// Decides whether a script-created (temporary) actor that its creator registers again may take over the existing
// server entity with the creator's description (AUD-NPC-01). The rule is pure so it can be tested without a server.
//
// The creator's description is only authoritative while the creator kept ownership the whole time: then the server
// state is exactly what the creator reported. Once ownership left the creator, other players may have killed, looted or
// damaged the actor, and the creator may not have received or applied that (out of range, declined grant, a request
// already in flight when ownership came back). Adopting its report resurrected corpses and restored looted inventory.
// Same principle as QuestEntityRegistry::ClassifyRegistration: a registration never resurrects a confirmed death or
// restores inventory that someone else changed. When the canonical state wins, the registrant is bound to the existing
// entity and receives the canonical state (EVB-REV-NPC01-01).
namespace DynamicAdoption
{
enum class Outcome
{
    Adopt,        // the creator's description replaces the server state; the creator stays the owner
    KeepCanonical // bind the registration to the existing entity; the server state is kept and sent to the registrant
};

struct Facts
{
    bool CanonicalDead;     // the server entity is dead
    bool ReportedDead;      // the registering creator reports it dead
    bool ReleasedByCreator; // ownership left the creator at least once (sticky: a later return does not prove the creator
                            // applied what happened meanwhile)
};

[[nodiscard]] inline constexpr Outcome Classify(const Facts& aFacts) noexcept
{
    // Never resurrect a confirmed death, whoever owns the actor.
    if (aFacts.CanonicalDead && !aFacts.ReportedDead)
        return Outcome::KeepCanonical;

    // Someone else had authority over the actor: the creator's report cannot be newer than the server state.
    if (aFacts.ReleasedByCreator)
        return Outcome::KeepCanonical;

    return Outcome::Adopt;
}
} // namespace DynamicAdoption
