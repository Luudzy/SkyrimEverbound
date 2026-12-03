---
name: evb-resume
description: Resume an Everbound task after a new session, interruption or compaction.
---

# evb-resume
1. Read the applicable AGENTS.md once per session. Verify branch and HEAD with the context helper below; do not fetch unless freshness is required.
2. Open the canonical Obsidian execution ledger and latest checkpoint, using the configured vault path. Find the active task ID and its unresolved dependencies. Read only the relevant sections. If unavailable, record the blocker and use the repo evidence; never invent ledger content.
3. Reconcile local changes and commits since the checkpoint. Preserve unrelated edits. Do not reset, re-run completed research, or replay old prompts.
4. Continue the highest-priority actionable task. Keep a compact checkpoint on completion or before compaction: task ID, base/head SHA, invariant, touched paths, test commands/results and build identity, evidence, blocker, next action. Update and verify the canonical ledger.
5. If a task needs external gameplay or evidence, record the exact blocker and continue independent tasks. No milestone closure based on offline tests.

Use `python Tools/Agent/evb_context.py --repo . --base <checkpoint-sha>` only with a real SHA; omit --base if unknown. Output is a bounded index, not a substitute for reading relevant diffs. See `references/checkpoint.md` only when writing a checkpoint.

For every implementation batch, obtain and record independent read-only `everbound-code-critic` review under `AGENTS.md` and `docs-everbound/ENGINEERING-REVIEW.md`. Resolve blocking findings and obtain re-review of the corrective diff before integration or publication.
