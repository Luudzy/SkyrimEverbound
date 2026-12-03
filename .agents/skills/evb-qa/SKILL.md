---
name: evb-qa
description: Build, test and package an Everbound candidate or verify a focused regression.
---

# evb-qa
Use AGENTS.md and current TestLab configuration, not guessed paths. Verify branch, runtime and toolchain. Choose smallest relevant production-path regression first; keep exact commands and exit codes. Use existing xmake targets and pytest suites; inspect current test selection before invoking. Do not hide skips or exclude robustness silently.
For noisy commands, use the existing RTK wrapper when appropriate, or `python Tools/Agent/evb_run.py -- <command> <args>` from repo root; it saves full output locally and prints a compact result with the real exit code. Open only relevant log ranges on failure. Do not pass secrets as command arguments or ingest raw dumps.
Candidate packaging requires clean coherent rebuild of client, server and headless from one source identity; use the existing verify_build_identity.py and SHA-256 manifest. Matching embedded version alone is insufficient. Record dirty/submodule state and applicable full-suite results; preserve unrelated edits. Never clean personal saves or install over live gameplay.
Offline test, smoke launch and gameplay certification are separate outcomes. Keep v0.2 open until its existing gate passes and maintainer approves.

For every implementation batch, obtain and record independent read-only `everbound-code-critic` review under `AGENTS.md` and `docs-everbound/ENGINEERING-REVIEW.md`. Resolve blocking findings and obtain re-review of the corrective diff before integration or publication.
