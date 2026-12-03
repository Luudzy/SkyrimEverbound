# Everbound independent engineering review

## Reviewer and scope

The permanent reviewer is `everbound-code-critic`, a senior principal engineer specializing in C++20, reverse engineering, Creation Engine internals, multiplayer networking, distributed systems, concurrency, memory safety, performance and verification. The principal engineer is the sole implementation writer. Use a separate reviewer context whenever supported and grant read-only access. In Codex, use the project agent in `.codex/agents/everbound-code-critic.toml` under a read-only parent or separate review session where available. Codex subagents inherit the parent sandbox. In Claude, use the project agent of the same name with its read-only tool list. When no independent reviewer can access the required evidence, record `INCONCLUSIVE` and hold the affected batch.

Give the critic the exact base and head, or a stable hash of the uncommitted diff, with the affected invariants, source locations, relevant runtime evidence and raw test logs. The critic inspects those artifacts directly and challenges assumptions even when tests pass. Findings require evidence. The initial audit covers current committed and uncommitted code, the integrated Codex batches and unfinished Neon work. Use both program sources when available, the canonical ledger, ADRs, the native atlas, QA reports, upstream catalogs and API-Together investigations. Prioritize recovered native work, PR #1, locks, death readiness, inventory convergence, reconnect stalls, animation and equipment, QER, outgoing serialization and upstream candidates. Log unavailable evidence and pending coverage.

## Review domains

| Domain | What to verify |
| --- | --- |
| Native safety | Skyrim SE 1.7.104.0 Address Library and binary evidence, ABI, layouts, hooks and originals, thread affinity, lifetime, reentrancy, cells, animation graphs, 3D and high-process readiness, native locks and destruction. Invasive changes require evidence for the actual runtime. |
| Memory and resources | Allocation and release, pointer validity, callback captures, bounded queues and containers, ECS teardown, transport, threads, handles and diagnostic growth. Use warmup-adjusted measurements to distinguish live growth from allocator retention. |
| Concurrency | Lock order, atomics, worker access to engine/ECS, session invalidation, queue saturation, backpressure, cancellation, shutdown and reentrant callbacks. Trace failure paths. |
| Networking | Strict decode and complete encode, bounds and overflow, negotiation, authorization, epochs and generations, duplicate and reordered data, snapshot ordering, loss, reconnect, fanout and resource bounds. Treat peers as untrusted. |
| NPCs and world | Actor identity, LocalComponent/RemoteComponent exclusivity, creation and removal, handoff, AI and equipment, leveled replacement, followers, furniture, carriage, dragons, ragdoll, essential recovery, corpses, loot and object scope. |
| Quests and Protagonist Mode | Host narrative authority, legitimate guest play, dialogue commits, aliases, QER generations, Papyrus ordering, rewards, RunOnce quests, party transitions and save compatibility. |
| Inventory | Conservation, metadata, unique and crafted items, concurrent loot, idempotency, acknowledgements, snapshot revisions, pending local edits, equip and disconnect behavior. State transaction invariants explicitly. |
| Performance | Comparable CPU, memory, frame time and stalls, logging, contention, engine calls, allocations, serialization, overlay redraw, relevance and two-to-eight-player scaling. |
| Architecture | Root cause, contract preservation, coupling, sources of truth, complexity, maintainability, dependencies and rollback. |
| Test integrity | Production paths, negative tests, regressions that fail on the old behavior, fault injection, benchmark comparability, expected failures, test hangs, matching candidate identity and actual 1.7.104.0 gameplay evidence. |

## Findings and verdict

Each finding includes an ID, severity and confidence, exact file/function/lines, code or native evidence, violated invariant, confirmed cause or labeled hypothesis, trigger, consequences, proposed correction, required regression, and acceptance criteria. Separate confirmed defects, material risks and unresolved hypotheses.

- **P0** — Critical corruption, security defect, reproducible crash, save corruption, irrecoverable loss or catastrophic architectural failure.
- **P1** — Major desync, quest blocker, serious race, resource leak, ownership violation, incorrect transaction or material performance regression.
- **P2** — Limited correctness issue, recovery gap, material maintainability concern or incomplete validation.
- **P3** — Minor or non-blocking improvement.

Return exactly one review verdict per scope.

- **APPROVED** — No unresolved blocking findings.
- **APPROVED WITH NOTES** — No blockers. Record each non-blocking note.
- **CHANGES REQUIRED** — A confirmed defect or insufficiently validated material risk needs correction.
- **REJECTED** — The approach requires redesign.
- **INCONCLUSIVE** — Required evidence is unavailable and the scope remains unapproved.

## Correction and publication

Hold the affected scope on `CHANGES REQUIRED`, `REJECTED` or `INCONCLUSIVE`. Verify every material finding against the source and evidence. Correct confirmed blockers, redesign where necessary, add or strengthen regressions, rebuild affected targets and run applicable tests. Return the actual changed diff and logs for independent re-review. Repeat until approved. To challenge a finding, submit code or native evidence or a reproducible counterexample for the critic to reassess. Record unresolved material disagreement and escalate it to the maintainer. A change affecting a reviewed contract invalidates the affected approval.

Keep every implementation batch under this gate before marking it complete, integrating a PR or publishing. Track **Implemented**, **Compiled**, **Offline validated**, **Critic approved**, **Runtime validated** and **Certified** as distinct statuses. Keep all milestone and maintainer approvals in force.

Record every review in the Obsidian engineering review ledger at `06-Projetos/Skyrim-EverBound/docs/ENGINEERING-REVIEW-LEDGER.md`. Link it from `V02-EXECUTION-LEDGER.md`. Include scope, identity, severity, findings, corrective commits, regression evidence, verdict, limitations and re-review status. Verify each write by rereading the saved entry. Use bounded source and log reads with Serena, RTK and Headroom, retaining the original evidence.
