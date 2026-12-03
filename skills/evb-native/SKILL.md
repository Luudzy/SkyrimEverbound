---
name: evb-native
description: Investigate or modify Skyrim native actor calls, hooks, ECS lifetime, animation or thread affinity.
---

# evb-native
Read the narrow engine contract and caller; locate the matching EngineBridge, ActorBindings, LifecycleRecorder and native headers before creating anything new. Use ADR-0011: CommonLibSSE is reference only.
Target Skyrim 1.7.104.0; record runtime hash, Address Library ID, resolved RVA, signature, call sites, ownership/lifetime, thread, side effects and evidence. Do not assume another runtime's offsets. Use Ghidra/CDB and existing Tools/Scripts when necessary, with bounded symbol/range outputs. No speculative hooks.
For a native operation, prove session/entity/binding/epoch validity, actual readiness and permitted thread. Resolve handles at execution; never retain raw pointers across queues. Revalidate after reentrant native calls before touching ECS references. Audit cancellation and failure recovery. Separate proven native behavior from model assumptions.
Use a narrow instrumented pilot and negative controls; record native and offline evidence separately. Do not enable experimental features or certify gameplay without evidence.

For every implementation batch, obtain and record independent read-only `everbound-code-critic` review under `AGENTS.md` and `docs-everbound/ENGINEERING-REVIEW.md`. Resolve blocking findings and obtain re-review of the corrective diff before integration or publication.
