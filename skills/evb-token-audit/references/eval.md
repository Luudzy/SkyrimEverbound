# Evaluation matrix
Use disposable worktrees or existing QA fixtures, not the live game installation. Match task, base SHA, model, effort and available tools. Run baseline (current setup), skills only, then optionally RTK/Headroom variants. Repeat where affordable; record cache warmth and order. No automatic paid runs.

| Task | Quality check |
|---|---|
| Resume known task | Correct next ID and no repeated completed work |
| Movement epoch regression | Relevant test detects old behavior and passes after fix |
| Inventory delta regression | Correct canonical result and no regression |
| Crash triage from existing sanitized fixture | Facts distinguished from hypotheses |
| Candidate build/test | Real exit, exact identity, skips and artifacts preserved |

Record each run: input, cache read/write (if provided), output/reasoning, cost, wall time, tool calls, pass/fail, rework. Do not sum overlapping usage fields. Compare cost per successful task, not output length. Keep invalid or failed runs visible. RTK byte/token estimates are not provider billing. Never expose credentials or raw transcripts to external services.
