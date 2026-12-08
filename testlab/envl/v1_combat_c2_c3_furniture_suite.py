"""Live Skyrim SE 1.7.104.0 Combat, C2/C3, Furniture/Sitting, P03-4 Chat & P-UP-334/645 Suite (ENVL v1.0).

Hardened against EVB-REV-V1-ENVL-PROBES-01:
- T1: strictly requires P2 CEF DOM receipt (`p2_ui_received is True`), P1 send, and zero parse errors.
- T2: requires mounted P2 + `#334` refusal log.
- T3: strictly requires observed HP reduction on P1 wolf from non-owner DamageActorValue before kill + dead convergence.
- T4: strictly verifies remote 3D unload/absence while away, target-anchored deferred recovery on return, AND post-return corpse loot parity.
- T5: verifies Delphine/Orgnar pose parity + essential bleedout (`p1_bleeding_out` or `<40 HP`) with P2 clamped alive (`p2_hp > 0`) and post-recovery convergence (`rec_dist < 25.0`).
"""
from __future__ import annotations

import argparse
import json
import re
import sys
import time
from pathlib import Path
from typing import Any

ENVL_DIR = Path(__file__).resolve().parent
TESTLAB_DIR = ENVL_DIR.parent
if str(TESTLAB_DIR) not in sys.path:
    sys.path.insert(0, str(TESTLAB_DIR))

from envl.live_harness import LiveSession, vec_dist, wait_until  # noqa: E402
from envl.stab026_experiment import capture_actor_snapshot  # noqa: E402


def find_temp_by_base(session: LiveSession, role: str, base_hex: str) -> str | None:
    r = session.db[role].call_tool("inspect", {"kind": "refs", "formType": "Actor", "radius": 3000, "limit": 80})
    for ref in (r.get("data") or {}).get("refs") or []:
        fid = str(ref.get("formId", ""))
        b = str((ref.get("base") or {}).get("formId", ""))
        if fid.upper().startswith("0XFF") and base_hex.upper() in b.upper():
            return fid
    return None


def get_item_count(session: LiveSession, role: str, ref_form: str, item_hex: str) -> int:
    r = session.db[role].papyrus_call("ObjectReference", "GetItemCount", ref_form, [{"form": f"0x{item_hex}"}])
    val = (r.get("data") or {}).get("returned")
    return int(val) if isinstance(val, (int, float)) else -1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-V1-COMBAT-UP-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--bin-p1", type=Path, required=True)
    ap.add_argument("--bin-p2", type=Path, required=True)
    ap.add_argument("--server-src", type=Path, required=True)
    args = ap.parse_args()

    session = LiveSession(args.run_id, bin_p1=args.bin_p1, bin_p2=args.bin_p2, server_src=args.server_src)
    summary: dict[str, Any] = {"run_id": args.run_id, "tests": {}}
    exit_code = 0
    try:
        rc = session.start(start_cell="qasmoke", connect=True)
        if rc != 0:
            exit_code = rc
            return session.close(rc)

        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "tgm"})
        time.sleep(1.5)

        session.eval_ui("P1", "skyrimtogether.launchParty('1'); 'ok'")
        time.sleep(1.5)
        session.eval_ui("P1", "skyrimtogether.createPartyInvite(2, '1'); 'ok'")
        time.sleep(1.5)
        session.eval_ui("P2", "skyrimtogether.acceptPartyInvite(1, '1'); 'ok'")
        time.sleep(2.0)

        # T1: P03-4 Live Chat Message (strictly requires P2 CEF DOM receipt)
        chat_token = f"EVB-P03-4-CHAT-{args.run_id[-6:]}"
        chat_res = session.eval_ui("P1", f"skyrimtogether.sendMessage(1, '{chat_token}', '1'); 'sent'")
        p2_ui_received = bool(
            wait_until(
                lambda: (
                    True
                    if (((session.eval_ui("P2", f"document.body.innerText.includes('{chat_token}')").get("response") or {}).get("result") or {}).get("result") or {}).get("value") is True
                    else None
                ),
                8.0,
                0.5,
            )
        )
        logs_t1 = session.read_new_client_logs()
        srv_t1 = session.read_server_log()
        p1_sent = chat_token in logs_t1.get("P1", "")
        parse_errors_t1 = ("Couldn't parse" in srv_t1) or any("Couldn't parse" in v for v in logs_t1.values())
        t1 = {
            "chat_token": chat_token,
            "eval_res": chat_res,
            "p1_sent": p1_sent,
            "p2_ui_received": p2_ui_received,
            "parse_errors": parse_errors_t1,
            "passed": bool(p1_sent and p2_ui_received and not parse_errors_t1),
        }
        session.rec("t1_p03_4_chat", **t1)
        summary["tests"]["t1_p03_4_chat"] = t1

        # T2: P-UP-334 Mounted Teleport Refusal
        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "cow Tamriel 5 -5"})
        wait_until(
            lambda: (
                session.db["P1"].inspect_ref("0x14").get("ok")
                and session.db["P2"].inspect_ref("0x14").get("ok")
                and str((session.db["P1"].inspect_ref("0x14").get("data") or {}).get("cell", "")) != "0x00032AE7"
                and str((session.db["P2"].inspect_ref("0x14").get("data") or {}).get("cell", "")) != "0x00032AE7"
            ),
            45.0,
            1.5,
        )
        time.sleep(5.0)
        session.db["P2"].call_tool("console", {"command": "player.placeatme 00023AB2 1"})
        horse_fid = wait_until(lambda: find_temp_by_base(session, "P2", "23AB2"), 15.0, 0.5)
        is_mounted_before = False
        tp_res = None
        if horse_fid:
            session.db["P2"].papyrus_call("ObjectReference", "SetActorOwner", horse_fid, [{"form": "0x00000007"}])
            time.sleep(0.5)
            session.db["P2"].papyrus_call("ObjectReference", "Activate", horse_fid, [{"form": "0x14"}, True])
            time.sleep(4.5)
            im = session.db["P2"].papyrus_call("Actor", "IsOnMount", "0x14", [])
            is_mounted_before = (im.get("data") or {}).get("returned") is True
            tp_res = session.eval_ui("P2", "skyrimtogether.teleportToPlayer(1, '1'); 'sent'")
            time.sleep(2.5)
        logs_t2 = session.read_new_client_logs()
        refused_334 = "Refused peer teleport while player is mounted (#334)" in logs_t2.get("P2", "")
        if horse_fid:
            session.db["P2"].papyrus_call("ObjectReference", "Disable", horse_fid, [False])
            time.sleep(1.5)
        t2 = {
            "horse_fid": horse_fid,
            "is_mounted_before_tp": is_mounted_before,
            "tp_res": tp_res,
            "refused_334_logged": refused_334,
            "passed": bool(is_mounted_before and refused_334),
        }
        session.rec("t2_pup334_mounted_teleport", **t2)
        summary["tests"]["t2_pup334_mounted_teleport"] = t2

        # T3: Non-owner Combat Damage (DamageActorValue) + HP change proof + Wolf Ragdoll
        session.db["P1"].call_tool("console", {"command": "player.placeatme 00023ABE 1"})
        wolf_p1 = wait_until(lambda: find_temp_by_base(session, "P1", "23ABE"), 15.0, 0.5)
        wolf_p2 = wait_until(lambda: find_temp_by_base(session, "P2", "23ABE"), 15.0, 0.5)
        t3: dict[str, Any] = {"wolf_p1": wolf_p1, "wolf_p2": wolf_p2, "passed": False}
        if wolf_p1 and wolf_p2:
            session.db["P1"].papyrus_call("Actor", "SetActorValue", wolf_p1, ["Health", 200.0])
            time.sleep(1.0)
            hp_before_p1 = (session.db["P1"].papyrus_call("Actor", "GetActorValue", wolf_p1, ["Health"]).get("data") or {}).get("returned")
            session.db["P2"].papyrus_call("Actor", "DamageActorValue", wolf_p2, ["Health", 40.0])
            time.sleep(2.5)
            hp_mid_p1 = (session.db["P1"].papyrus_call("Actor", "GetActorValue", wolf_p1, ["Health"]).get("data") or {}).get("returned")
            hp_mid_p2 = (session.db["P2"].papyrus_call("Actor", "GetActorValue", wolf_p2, ["Health"]).get("data") or {}).get("returned")
            hp_dropped_on_owner = (
                isinstance(hp_before_p1, (int, float))
                and isinstance(hp_mid_p1, (int, float))
                and hp_mid_p1 < hp_before_p1
            )
            session.db["P1"].papyrus_call("Actor", "Kill", wolf_p1, [{"form": "0x14"}])
            time.sleep(4.0)
            s1 = capture_actor_snapshot(session, "P1", wolf_p1)
            s2 = capture_actor_snapshot(session, "P2", wolf_p2)
            dist = vec_dist(s1.get("ref_pos"), s2.get("ref_pos"))
            t3 = {
                "wolf_p1": wolf_p1,
                "wolf_p2": wolf_p2,
                "hp_before_p1": hp_before_p1,
                "hp_mid_p1": hp_mid_p1,
                "hp_mid_p2": hp_mid_p2,
                "hp_dropped_on_owner": hp_dropped_on_owner,
                "dead_both": (s1.get("alive") is False and s2.get("alive") is False),
                "dead_ref_dist": dist,
                "passed": bool(hp_dropped_on_owner and s1.get("alive") is False and s2.get("alive") is False and dist is not None and dist < 25.0),
            }
        session.rec("t3_combat_magic_wolf", **t3)
        summary["tests"]["t3_combat_magic_wolf"] = t3

        # T4: Astra C2 Late-Arrival / 3D-Absent Remote Death + Recovery + Corpse Loot
        session.db["P1"].call_tool("console", {"command": "player.placeatme 000B6CE1 1"})
        bandit_p1 = wait_until(lambda: find_temp_by_base(session, "P1", "B6CE1"), 15.0, 0.5)
        bandit_p2 = wait_until(lambda: find_temp_by_base(session, "P2", "B6CE1"), 15.0, 0.5)
        t4: dict[str, Any] = {"bandit_p1": bandit_p1, "bandit_p2": bandit_p2, "passed": False}
        if bandit_p1 and bandit_p2:
            # Give bandit a distinct Ruby before P2 leaves so we can verify loot on return!
            session.db["P1"].papyrus_call("ObjectReference", "AddItem", bandit_p1, [{"form": "0x00063B44"}, 1, True])
            time.sleep(1.5)
            session.db["P2"].call_tool("console", {"command": "coc RiverwoodRiverwoodTrader"})
            time.sleep(5.0)
            away_snap = capture_actor_snapshot(session, "P2", bandit_p2)
            p2_no_3d_away = away_snap.get("loaded3D") is not True
            session.read_new_client_logs()  # clear pre-kill logs
            session.db["P1"].papyrus_call("Actor", "Kill", bandit_p1, [{"form": "0x14"}])
            time.sleep(4.0)
            session.db["P2"].call_tool("console", {"command": "cow Tamriel 5 -5"})
            time.sleep(8.0)
            bandit_p2_ret = wait_until(lambda: find_temp_by_base(session, "P2", "B6CE1"), 15.0, 0.5)
            logs_t4 = session.read_new_client_logs()
            p2_t4_log = logs_t4.get("P2", "")
            target_hex = bandit_p2_ret[2:] if bandit_p2_ret and bandit_p2_ret.lower().startswith("0x") else (bandit_p2_ret or "")
            target_sid = None
            if target_hex:
                m_spawn = re.search(
                    rf"CharacterSpawnRequest,\s*server id:\s*([0-9A-Fa-f]+),\s*form id:\s*0*{re.escape(target_hex.lstrip('0'))}\b",
                    p2_t4_log,
                    re.I,
                )
                if m_spawn:
                    target_sid = m_spawn.group(1)
            # ENVL-F2: anchor recovery verification to the target bandit's FormID or correlated ServerId.
            recovery_logged = False
            if target_hex:
                form_pat = rf"0*{re.escape(target_hex.lstrip('0'))}\b"
                for line in p2_t4_log.splitlines():
                    if any(m in line for m in ("WaitingFor3D", "KillAfter", "PendingRemoteDeath", "Applied 3D", "dead: true")):
                        if re.search(form_pat, line, re.I) or (target_sid and re.search(rf"\b0*{re.escape(target_sid.lstrip('0') or '0')}\b", line, re.I)):
                            recovery_logged = True
                            break
            s1_b = capture_actor_snapshot(session, "P1", bandit_p1)
            s2_b = capture_actor_snapshot(session, "P2", bandit_p2_ret) if bandit_p2_ret else {}
            dist_b = vec_dist(s1_b.get("ref_pos"), s2_b.get("ref_pos")) if bandit_p2_ret else None
            loot_ok = False
            ruby_before = -1
            ruby_after = {}
            if bandit_p2_ret:
                ruby_before = get_item_count(session, "P2", bandit_p2_ret, "00063B44")
                session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", bandit_p2_ret, [{"form": "0x00063B44"}, 1, True, {"form": "0x14"}])
                time.sleep(2.5)
                ruby_after = {
                    "P1": get_item_count(session, "P1", bandit_p1, "00063B44"),
                    "P2": get_item_count(session, "P2", bandit_p2_ret, "00063B44"),
                }
                loot_ok = ruby_before >= 1 and ruby_after == {"P1": 0, "P2": 0}
            t4 = {
                "bandit_p1": bandit_p1,
                "bandit_p2_before": bandit_p2,
                "bandit_p2_after_return": bandit_p2_ret,
                "p2_no_3d_away": p2_no_3d_away,
                "recovery_logged": recovery_logged,
                "p1_alive": s1_b.get("alive"),
                "p2_alive": s2_b.get("alive"),
                "p2_loaded3D": s2_b.get("loaded3D"),
                "ref_dist": dist_b,
                "loot": {"ruby_before": ruby_before, "ruby_after": ruby_after, "ok": loot_ok},
                "passed": bool(
                    p2_no_3d_away
                    and recovery_logged
                    and bandit_p2_ret
                    and s1_b.get("alive") is False
                    and s2_b.get("alive") is False
                    and s2_b.get("loaded3D") is True
                    and dist_b is not None
                    and dist_b < 25.0
                    and loot_ok
                ),
            }
        session.rec("t4_c2_3d_unload_remote_death", **t4)
        summary["tests"]["t4_c2_3d_unload_remote_death"] = t4

        # T5: P-UP-645 Essential NPC Bleedout + Furniture/NPC Pose Parity
        session.db["P1"].call_tool("console", {"command": "coc RiverwoodSleepingGiantInn"})
        time.sleep(6.0)
        session.db["P2"].call_tool("console", {"command": "coc RiverwoodSleepingGiantInn"})
        time.sleep(6.0)

        npc_checks: dict[str, Any] = {}
        for name, fid in (("Delphine", "0x00013485"), ("Orgnar", "0x00013486")):
            n1 = capture_actor_snapshot(session, "P1", fid)
            n2 = capture_actor_snapshot(session, "P2", fid)
            z_diff = abs((n1.get("ref_pos") or [0, 0, 0])[2] - (n2.get("ref_pos") or [0, 0, 0])[2]) if (n1.get("ref_pos") and n2.get("ref_pos")) else None
            npc_checks[name] = {
                "ref_dist": vec_dist(n1.get("ref_pos"), n2.get("ref_pos")),
                "z_diff": round(z_diff, 3) if z_diff is not None else None,
                "loaded3D": {"P1": n1.get("loaded3D"), "P2": n2.get("loaded3D")},
            }

        session.db["P1"].papyrus_call("Actor", "DamageActorValue", "0x00013485", ["Health", 500.0])
        time.sleep(0.8)
        d1_bleed = capture_actor_snapshot(session, "P1", "0x00013485")
        d2_bleed = capture_actor_snapshot(session, "P2", "0x00013485")
        bleed_p1 = (session.db["P1"].papyrus_call("Actor", "IsBleedingOut", "0x00013485", []).get("data") or {}).get("returned")
        bleed_p2 = (session.db["P2"].papyrus_call("Actor", "IsBleedingOut", "0x00013485", []).get("data") or {}).get("returned")
        hp_bleed_p1 = (session.db["P1"].papyrus_call("Actor", "GetActorValue", "0x00013485", ["Health"]).get("data") or {}).get("returned")
        hp_bleed_p2 = (session.db["P2"].papyrus_call("Actor", "GetActorValue", "0x00013485", ["Health"]).get("data") or {}).get("returned")
        session.db["P1"].papyrus_call("Actor", "RestoreActorValue", "0x00013485", ["Health", 500.0])
        session.db["P1"].papyrus_call("Actor", "StopCombat", "0x00013485", [])
        time.sleep(3.5)
        d1_rec = capture_actor_snapshot(session, "P1", "0x00013485")
        d2_rec = capture_actor_snapshot(session, "P2", "0x00013485")
        rec_dist = vec_dist(d1_rec.get("ref_pos"), d2_rec.get("ref_pos"))
        t5 = {
            "npc_pose_parity": npc_checks,
            "delphine_bleedout": {
                "p1_alive": d1_bleed.get("alive"),
                "p2_alive": d2_bleed.get("alive"),
                "p1_bleeding_out": bleed_p1,
                "p2_bleeding_out": bleed_p2,
                "p1_hp": hp_bleed_p1,
                "p2_hp": hp_bleed_p2,
            },
            "delphine_recovered": {
                "p1_alive": d1_rec.get("alive"),
                "p2_alive": d2_rec.get("alive"),
                "ref_dist": rec_dist,
            },
            "passed": bool(
                d1_bleed.get("alive") is True
                and d2_bleed.get("alive") is True
                and (bleed_p1 is True or (isinstance(hp_bleed_p1, (int, float)) and hp_bleed_p1 < 40.0))
                and isinstance(hp_bleed_p2, (int, float))
                and hp_bleed_p2 > 0.0
                and d1_rec.get("alive") is True
                and d2_rec.get("alive") is True
                and rec_dist is not None
                and rec_dist < 25.0
                and (npc_checks["Delphine"]["ref_dist"] is not None and npc_checks["Delphine"]["ref_dist"] < 25.0)
                and (npc_checks["Orgnar"]["ref_dist"] is not None and npc_checks["Orgnar"]["ref_dist"] < 25.0)
            ),
        }
        session.rec("t5_pup645_essential_and_npcs", **t5)
        summary["tests"]["t5_pup645_essential_and_npcs"] = t5

        summary["passed"] = all(t.get("passed") for t in summary["tests"].values())
        session.rec("suite_verdict", passed=summary["passed"], per_test={k: v.get("passed") for k, v in summary["tests"].items()})
        if not summary["passed"]:
            exit_code = 2

        (session.out_dir / "summary.json").write_text(
            json.dumps(summary, indent=2, ensure_ascii=False, default=str), "utf-8"
        )
    except Exception as exc:
        session.rec("unhandled_exception", error=str(exc))
        exit_code = 10
    finally:
        exit_code = session.close(exit_code)
    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
