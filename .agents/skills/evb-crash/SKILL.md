---
name: evb-crash
description: Triage crash dumps, lifecycle traces, native access violations or suspected deadlocks.
---

# evb-crash
Identify exact candidate SHA, binary hashes, runtime, PDBs, PID and session. Use existing TestLab logscan and flight-recorder decoder; capture narrow relevant intervals. Never upload personal saves, proprietary binaries, raw dumps or secret-bearing logs.
Use a matching dump and symbols if present. Inspect exception context, module base, faulting instruction, stack and relevant threads using CDB/WinDbg. Correlate monotonic lifecycle events, binding/ownership and native operation scopes; last log line is not causation. Distinguish first-chance and fatal exceptions.
Inspect CrashHandler and recorder only when relevant: blocking I/O, reentrancy, slot claims, retention and handler lifetime. Prefer external QA capture if supported. Never dereference arbitrary actor pointers in a crash handler. No speculative native fix when evidence is absent.
Output only: signature, evidence locations, confirmed facts, hypotheses, reproduction, next minimal test, blocker. Keep raw evidence local.

For every implementation batch, obtain and record independent read-only `everbound-code-critic` review under `AGENTS.md` and `docs-everbound/ENGINEERING-REVIEW.md`. Resolve blocking findings and obtain re-review of the corrective diff before integration or publication.
