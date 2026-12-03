---
name: evb-protocol
description: Implement or review actor replication, ownership epochs, wire messages and packet ordering.
---

# evb-protocol
Read `Code/encoding/Protocol.h`, relevant message/handler pairs and the corresponding row in `docs/PROTOCOL-CONTRACT-MATRIX.md`. Trace sender -> decode -> authorization -> mutation -> relay -> receiver. Read only affected functions.
State the invariant first: entity identity, sender authority, session/epoch, revision/tick, scope, compatibility and resource bounds. Keep canonical acceptance separate from presentation buffering. Do not assume reliable and unreliable traffic share ordering.
Reproduce via existing TPTests or TestLab/headless paths; cover old/missing/zero/future epochs, duplicates, A-B-A handoff, lower new-owner ticks, reconnect, malformed populated messages and legacy policy. Test only cases relevant to changed contract. Preserve legitimate non-owner interactions. Never advertise incomplete capabilities.
Use existing codecs and bounded readers; validate both directions and update protocol matrix. Prefer negotiated changes; no broad rewrite. Record precise tests and limitations.

For every implementation batch, obtain and record independent read-only `everbound-code-critic` review under `AGENTS.md` and `docs-everbound/ENGINEERING-REVIEW.md`. Resolve blocking findings and obtain re-review of the corrective diff before integration or publication.
