# Everbound 1.0.1 combat requalification handoff

Evidence audit, 2026-12-10. Product baseline 2aa70e3c9f998448e78fb7cddcea3adc0eb922ce (official Foundation, Skyrim SE 1.7.104.0). Antigravity worktree was at b7fb8a2e with four untracked STAB-029 probes. The recovered script copies were hashed and preserved separately. Their timestamps and hashes describe the captured source, since the active scripts evolved across runs. Raw logs and live configuration stay with the local ENVL evidence.

## Recovered executions

All five ENVL-STAB029 runs below authenticated two clients against the official build, and the save guard verified 2119/2119. The run-specific server INIs specify uDifficulty=4, bAutoPartyJoin=true, bProtagonistMode=true, bEnablePvp=false, bEnableItemDrops=false, bEnableMiscQuestSync=false and bSyncPlayerCalendar=false. The maintainer's full load order, runtime difficulty readback, mods and save context are unknown.

| Run suffix | Terminal evidence | Recovered conclusions |
| --- | --- | --- |
| REPRO-2aa70e3c-01 | Code 0, summary | P2 sword and Spell.Cast Firebolt on exterior bandit B6CE1 / ServerId 28. Both clients 300→290.2657→276.5468, with matching player 2 deltas. Isolated RemoteCast case no validated impact. The later forced health setup began with divergent death state. |
| MATRIX-2aa70e3c-01 | Code 10, no summary. Per-case evidence intact before LiveSession.port exception. | A1/A3 sword and unarmed on Bleak Falls 39FE4 / ServerId 31: 435→428.1039→424.5215 on both. A4 Flames: 22 accepted health deltas; owner 407.8038, replica 407.4879 at the end of that window. A5 carried over small deltas, so HP change cannot qualify an arrow. A6 measured three guest deltas of −12.155399 on 39FE2 / ServerId 20, owned by P1 at epoch 1. Starting HP 35 reached −1.4662 on the owner and 1.0 on the replica. P1 confirmed death, the server propagated true, P2 applied physics=1, and both samples showed the actor dead. The samples do not time the onset of the 1.0 floor separately from death acceptance. |
| MATRIX2-2aa70e3c-01 | Code 9, summary; gameplay results retained independently of teardown | B1 wolf 222→200.5581. D1/D2 guest-owned bandit 335→324.6558→317.7597. E1 simultaneous melee 628.5382→612.3837. F1 ServerId 2B moved to P2, epoch 1→2, and HP 612.3837→605.9218 was observed by P1 on return. Server assignment still showed P2 as owner. C1 measured damage but the server retained the two initial connections, so the reconnect label is unverified. G1 player HP 100→100 with PvP disabled; guest deltas in that window are for NPCs and do not prove an impact on P1. H1 measured Delphine (13485 / 20000A), although the probe labeled her Alvor. Observed HP 190→136.4186 and both alive; no measured lethal transition. |
| DEEP-2aa70e3c-01 | Code 9, summary | Both disconnect/reconnect cycles recorded. All seven attack windows had unchanged HP without positive target-impact evidence. The script continued after input calls without using their result as an attack oracle. |
| DEEP-2aa70e3c-02 | Code 9 at 19:51:27 BRT, summary with all seven cases, released soak lease | Power attack, bow, continuous Flames and poison (cases 1–4) remain inconclusive. No matching guest damage, HP change or confirmed target impact. Case 5 interior after reconnection 835→828.4088, ServerId 43/player 3. Case 6 guard released on the same target 828.4088→821.8176, ServerId 43/player 3. Case 7 exterior after reconnection 435→428.3995, B6CE1 / ServerId 60/player 4. The source fallback used animation swings after mouse input, so the accepted damage does not isolate the input mechanism. |

Server.log confirms the two actual P2 connection replacements in DEEP-02: exit at 19:48:18.112 and new connection at 19:48:21.120; exit at 19:50:25.450 and new connection at 19:50:27.990. The live helper tests cumulative log presence/count, so use these exact server records rather than treating the helper's return as proof. These three DEEP-02 cases establish damage after reconnection under the observed fixture conditions.

The P4 follow-up counted a health event on 39FE2 / ServerId 29 while sampling 39FE4 / ServerId 33. That observation is an oracle mismatch. The broad claim that a guest never damages actors is undermined by the successful controls. The cause of the manual report remains inconclusive.

## Independent evidence review

The reviewer rejected attributions beyond the recorded events. The table incorporates the corrected A5, A6, C1, F1, G1, H1 and DEEP-02 readings. The reviews cover local evidence and attribution. Product behavior and the exact release candidate still require their own qualification.

## Next manual capture

1. Use two isolated clients, matching build and the observed difficulty/party/PvP configuration. Record actual difficulty for each client, plugin load order or fingerprints, cell, save context, difficulty overrides and relevant debuffs before combat. Preserve personal files. Start with two naturally active enemies and a two-client view of the encounter.
2. Mark attempts individually with the timestamp in each log, attack source and expected target. Capture actual launch, impact or effect onset, and associate local FormIDs with ServerId, owner and epoch. Avoid matching by actor name or by all damage from a sender. Use one attack at a time as a control before multiple sources. Mark misses and unobserved attacks as inconclusive.
3. Capture HP, IsDead, 3D and animation state on both clients, server admission/death events, and post-action ragdoll, knockdown, paralysis, AI activity, dialogue, recovery and essential/protected status. Witchmist Grove is a candidate, not a confirmed match for the maintainer's scene. The earlier probes found the refs but stopped before action because 3D was absent.
4. Obtain a real power attack, arrow impact, continuous Flames and poison on confirmed targets. For an interrupted action or reconnection, use the old connection closure and a new server connection. Isolate per-effect ticks; clear or wait out Flames before an arrow case. Verify equipment and poison application rather than interpreting command success as applied damage.
5. For RQ/STAB-030, replay the original arrow-to-lamp scene with the reviewed fixture from 22e1cfb. DevBench input readiness was false in the Codex rehearsals. Keep that guard and collect a real gameplay shot when ready. Existing direct destruction controls prove per-client stage divergence in both directions; they do not prove an arrow impact or hazard-damage attribution. Capturing the minimum native contract for replication remains open.

## Status

No speculative change to authority, no production correction or new candidate from this recovery. Remaining coverage includes multi-enemy natural combat, longer sessions, target switches, powers, bow, continuous input and concurrent combat effects. All mutations in future tests must stay inside the isolated lab. Recovery keeps 22e1cfb and the reviewed/rejected diagnostic history intact.
