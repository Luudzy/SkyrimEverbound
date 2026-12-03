# Minimal checkpoint (append to canonical ledger, not a parallel backlog)
- task ID / status / date
- base SHA -> HEAD SHA; unrelated local changes (paths only)
- invariant and changed files
- test commands, exits, pass/fail/skip, binary identity if relevant
- evidence pointers; native/ingame status
- precise blocker and next actionable step
Keep it short; link evidence instead of copying full output. Never overwrite the historical ledger.
