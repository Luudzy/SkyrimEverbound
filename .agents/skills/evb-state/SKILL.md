---
name: evb-state
description: Repair shared inventory, QER, corpse dormancy, objects or narrative state consistency.
---

# evb-state
Read only the relevant server/client handlers, state model and active ADR. Reuse existing inventory revisions, operation IDs, QER and CorpseDormancy. Establish canonical identity, narrative scope, authority and revision rules before changing behavior.
Trace registration, mutation, relay, unloading, reassignment and recovery. A binding or stale snapshot is not a state mutation. Validate party/solo scope through replication and transfer, not just lookup. Preserve Protagonist Mode and legitimate guest play.
For inventory, distinguish requested versus actually applied deltas, item metadata, split stacks, snapshot ordering and conservation; preserve quest items and legitimate non-owner loot. For death/dormancy, preserve confirmed death and remaining loot; verify identity, equal/older revision rejection, bounds, reservation/activation failure. ADR-0015 remains experimental and off by default.
Test production paths with concurrent actions, duplicate packets, stale state, re-entry and disconnect where relevant. Do not conflate an isolated model test with a server or gameplay pass.

For every implementation batch, obtain and record independent read-only `everbound-code-critic` review under `AGENTS.md` and `docs-everbound/ENGINEERING-REVIEW.md`. Resolve blocking findings and obtain re-review of the corrective diff before integration or publication.
