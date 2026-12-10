# RQ/STAB-030 root-hit replication (environmental destruction)

Status: **Implemented, Compiled, Offline validated, Critic approved (APPROVED WITH NOTES). Runtime validated: NOT RUN (lab blocked). Certified: no.**

Base `53fbd690`, commit `b0be214c` on `agent/codex-combat-requalification`. Review identity `9c18be61609feed7b7d08ad7b08d92ce233f11f4f8e2944d443460830d77c7ea` (EVB-REV-STAB030-ROOT-HIT-R05, after four earlier rounds on `4ba84757`, `f22a52eb`, `aeb19326`).

## Problem

The Bleak Falls lamp `0009B0E2` (script `TrapFallingOilLampColLayer`, chain of seven references) and its oil pool `0009B0E0` reach stage 2 on the client that owns the attacker and stay at -1 on the other. Every client simulates destructibles and scripts locally; only the **trigger** is lost, because a hit by a player or owned actor lands on one client only.

## Design

Replicate the root hit, never the stages.

1. The owner client sinks `TESHitEvent` (engine threads), copies scalars and queues them. On the main thread the hit is **parked** until the same target is seen to advance its destruction stage (`TESDestructionStageChangedEvent`, either order, 250 ms lead, 1500 ms window). Only destructibles that react are ever reported.
2. `EnvironmentalHitRequest` (client opcode 0x39) goes to the server. The server checks the `kCapEnvironmentalHit` capability (bit 7), attacker ownership, same-cell scope, a per-sender and a shared per-target budget, then relays `NotifyEnvironmentalHit` (server opcode 0x3C) to capable peers in scope.
3. The peer replays a synthetic `TESHitEvent` through the native dispatcher (Address Library ID 38668) with the **remote actor** as aggressor, only when the target is intact (`GetCurrentDestructionStage`, ID 14170, returns -1), was not hit natively in the last 500 ms and was not already replayed in 3 s. Source and projectile forms are type-checked on the receiver. Scripts, stages, explosions and fire then run locally.

Damage authority is unchanged: `HookDamageActor` does not apply damage attributed to a remote player on a peer, so the owner's guest deltas stay the single source.

Protocol is additive: protocol version stays 7, opcodes appended, capability bit 7 (masked in the handshake on 1.6.1170).

## Evidence

- TPTests: all passed (260 cases, 92981 assertions on the committed candidate), including 21 `[environmental.hit]` cases (policy, limiter, pending-root table, strict wire round trips, truncation sweep, capability).
- Client, server and TPProcess build ok at `b0be214c`; staged trace build `D:/tmp/evb-envl/rc-staging/trace-b0be214c`, identity `v1.8.4-252-gb0be214c` CONSISTENT.
- Native contracts (1.7.104.0, SHA-256 `846EFCCF…F1402F`): hit dispatcher ID 38668 confirmed by disassembly of the projectile impact publisher (ID 43849, call at 0x1407e61cd).

## Native validation: NOT RUN

`testlab/envl/stab030_replication_probe.py` (melee swing at the lamp, both clients sampled, second-hit control) was run three times (`STAB030-ROOT-HIT-B0BE214C-01/02/03`). All three ended `INCONCLUSIVE_PREFLIGHT` (exit 6, 7, 6) before any hit: the clients stayed on the main menu (a menu message box appeared on P2) and the first DevBench main-thread task timed out. No behaviour of the fix was observed. Saves guard: 2036/2036, no save changed; run 01 left `SkyrimPrefs.ini` rewritten by the engine with float formatting only (`10000.0000` vs `10000`). No orphan processes, HKCU restored. Hypothesis, not proven: the game windows lose frames while the desktop is in active use. Re-run when the lab can have the foreground.

## Known limitations (record, do not hide)

- Roots are limited to targets that change destruction stage. Scripted non-destructible triggers (OnHit bells, traps) are intentionally not replicated.
- **Late join, reconnection and return to the cell are not covered**: a peer that was elsewhere when the hit was relayed never receives it (no per-cell root registry yet). This is an acceptance criterion of STAB-030 and stays open.
- Scope degrades to an exact same-cell match for objects without an ObjectComponent, so neighbouring exterior cells are not covered.
- With PvP disabled, damage caused by a player's cascade does not hurt the other player (consistent with the damage policy, different from vanilla). Not verified in game, including that no damage is duplicated on NPCs.
- The 500 ms native-hit settle window assumes the stage advances within about 0.1 s (one observed chain).
- The new sinks cannot be unregistered (native routine ID 54522 unverified); `World::~World` detaches them through a flag. A residual in-flight race at process teardown is accepted (P3). The activate sink has the same pre-existing gap.
- 1.6.1170 branches (#if guards and stubs) were reviewed by inspection only: **NOT BUILT**.
- Stage events are always queued; their rate per cell load was not measured.
- Server authorization has no test (no server harness); only policy and wire contract are covered offline.

## Required before certification

Native two-client run for attacker P1 and P2 (stages equal on both, single replay, second hit skipped), negative control with a non-destructible scripted target, NPC and second player in the oil radius with HP read on both clients, simultaneous hit, relayed arrow landing natively, capability off on one side, reconnect and cell return (needs the registry above).
