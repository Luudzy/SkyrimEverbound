---
name: evb-token-audit
description: Measure actual agent token cost or investigate repeated context and expensive tool output.
---

# evb-token-audit
Use only when auditing cost, not for every task. Compare matched task, commit, model, effort, harness and tool configuration. Start independent sessions; report cache state separately. Record actual provider/FCC usage fields (input, cached/cache-write if available, output, reasoning if available, currency, duration), tool count, correctness and rework. Missing data is unknown, not zero.
Use RTK's reported output reduction only as a diagnostic estimate, not billed savings. Check whether Headroom/proxy changes caching, drops critical evidence or adds overhead. Avoid double-compressing exact code, packets, dumps or failing assertions. Keep raw artifacts recoverable locally and only inspect bounded relevant excerpts.
Compare baseline versus skills-only, then compression variants if worthwhile. No changes to provider settings, global hooks or MCPs without explicit authorization. Do not declare savings unless measured; retain quality gates. Use `references/eval.md` for the small repeatable evaluation matrix.

For every implementation batch, obtain and record independent read-only `everbound-code-critic` review under `AGENTS.md` and `docs-everbound/ENGINEERING-REVIEW.md`. Resolve blocking findings and obtain re-review of the corrective diff before integration or publication.
