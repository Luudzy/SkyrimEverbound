"""Live Skyrim SE 1.7.104.0 Representative Quest Progression, Riften Gate Exclusion & Inventory Parity Suite (ENVL v1.0).

Hardened against EVB-REV-V1-ENVL-PROBES-01:
- Q1: strictly checks explicit boolean `eq_on_raw is True`, `eq_off_raw is False`, AND `bool(reconn_ids)`.
- Q2: correlates server Protagonist Mode rejection logs with BOTH MS13 (`39645`) and MQ104 (`2610c`), AND requires `riften_after == {"P1": 200, "P2": 0}`.
- Q3: requires BOTH Draugr equipped weapons observed (non-null) and identical (`w1 == w2`).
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


def get_item_count(session: LiveSession, role: str, ref_form: str, item_hex: str) -> int:
    r = session.db[role].papyrus_call("ObjectReference", "GetItemCount", ref_form, [{"form": f"0x{item_hex}"}])
    val = (r.get("data") or {}).get("returned")
    return int(val) if isinstance(val, (int, float)) else -1


def get_quest_stage(session: LiveSession, role: str, quest_hex: str) -> int:
    r = session.db[role].papyrus_call("Quest", "GetCurrentStageID", f"0x{quest_hex}", [])
    val = (r.get("data") or {}).get("returned")
    return int(val) if isinstance(val, (int, float)) else -1


def find_temp_by_base(session: LiveSession, role: str, base_hex: str) -> str | None:
    r = session.db[role].call_tool("inspect", {"kind": "refs", "formType": "Actor", "radius": 3000, "limit": 80})
    for ref in (r.get("data") or {}).get("refs") or []:
        fid = str(ref.get("formId", ""))
        b = str((ref.get("base") or {}).get("formId", ""))
        if fid.upper().startswith("0XFF") and base_hex.upper() in b.upper():
            return fid
    return None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-V1-QUESTS-INV-" + time.strftime("%Y%m%d-%H%M%S"))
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

        # Q1: P-INV-1 + P-INV-3 + Equip/Unequip/Consume + Reconnect (qasmoke)
        CHEST = "0x000C2CE4"
        AMETHYST = "00063B46"
        DAGGER = "0001397E"
        POTION = "0003EADE"

        session.db["P1"].call_tool("console", {"command": f"player.additem {AMETHYST} 5"})
        session.db["P1"].call_tool("console", {"command": f"player.additem {DAGGER} 1"})
        session.db["P1"].call_tool("console", {"command": f"player.additem {POTION} 1"})
        time.sleep(1.5)
        session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{AMETHYST}"}, 5, True, {"form": CHEST}])
        time.sleep(2.5)
        ch_after_dep = {r: get_item_count(session, r, CHEST, AMETHYST) for r in ("P1", "P2")}
        session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{AMETHYST}"}, 2, True, {"form": "0x14"}])
        time.sleep(2.5)
        session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{AMETHYST}"}, 1, True, {"form": "0x14"}])
        time.sleep(2.5)
        session.db["P1"].papyrus_call("Actor", "EquipItem", "0x14", [{"form": f"0x{DAGGER}"}, False, True])
        time.sleep(1.0)
        eq_on_raw = (session.db["P1"].papyrus_call("Actor", "IsEquipped", "0x14", [{"form": f"0x{DAGGER}"}]).get("data") or {}).get("returned")
        session.db["P1"].papyrus_call("Actor", "UnequipItem", "0x14", [{"form": f"0x{DAGGER}"}, False, True])
        time.sleep(1.0)
        eq_off_raw = (session.db["P1"].papyrus_call("Actor", "IsEquipped", "0x14", [{"form": f"0x{DAGGER}"}]).get("data") or {}).get("returned")
        pot_before = get_item_count(session, "P1", "0x14", POTION)
        session.db["P1"].papyrus_call("Actor", "EquipItem", "0x14", [{"form": f"0x{POTION}"}, False, True])
        time.sleep(1.5)
        pot_after = get_item_count(session, "P1", "0x14", POTION)

        before_ids = set(session.connection_ids())
        session.eval_ui("P2", "skyrimtogether.disconnect('1'); 'disconn'")
        time.sleep(3.5)
        session.eval_ui("P2", f"skyrimtogether.connect('127.0.0.1', {session.server_port}, ''); 'reconn'")
        reconn_ids = wait_until(lambda: (lambda ids: ids if len(set(ids) - before_ids) >= 1 else None)(session.connection_ids()), 20.0, 0.5)
        time.sleep(4.0)

        ch_after_reconn = {r: get_item_count(session, r, CHEST, AMETHYST) for r in ("P1", "P2")}
        p1_am = get_item_count(session, "P1", "0x14", AMETHYST)
        p2_am = get_item_count(session, "P2", "0x14", AMETHYST)
        srv_log_q1 = session.read_server_log()
        dup_inv_ops = srv_log_q1.count("Ignored duplicate inventory operation")
        q1 = {
            "ch_after_deposit": ch_after_dep,
            "ch_after_reconnect": ch_after_reconn,
            "p1_amethyst": p1_am,
            "p2_amethyst": p2_am,
            "total_amethyst_conserved": (ch_after_reconn["P1"] + p1_am + p2_am),
            "equip_unequip": {"equipped": eq_on_raw, "unequipped": (eq_off_raw is False)},
            "reconnected": bool(reconn_ids),
            "potion_consume": {"before": pot_before, "after": pot_after},
            "dup_inv_ops": dup_inv_ops,
            "passed": bool(
                ch_after_dep == {"P1": 5, "P2": 5}
                and ch_after_reconn == {"P1": 2, "P2": 2}
                and p1_am == 1
                and p2_am == 2
                and eq_on_raw is True
                and eq_off_raw is False
                and bool(reconn_ids)
                and pot_before == 1
                and pot_after == 0
                and dup_inv_ops == 0
            ),
        }
        session.rec("q1_pinv1_pinv3_equip_consume_reconnect", **q1)
        summary["tests"]["q1_pinv1_pinv3_equip_consume_reconnect"] = q1

        # Q2: Protagonist Mode Matrix (MS13 + MQ104 + Riften Gate 0xAA0B3 exclusion)
        p2_pid_matches = [int(m) for m in re.findall(r"New player '[^']*' \[[^\]]+\] connected.*?id[:\s=]+(\d+)", srv_log_q1, re.I)]
        p2_player_id = p2_pid_matches[-1] if p2_pid_matches else 3
        session.eval_ui("P1", "skyrimtogether.launchParty('1'); 'ok'")
        time.sleep(1.5)
        for cand_id in (2, 3, p2_player_id):
            session.eval_ui("P1", f"skyrimtogether.createPartyInvite({cand_id}, '1'); 'ok'")
            time.sleep(0.5)
        time.sleep(1.0)
        session.eval_ui("P2", "skyrimtogether.acceptPartyInvite(1, '2'); 'ok'")
        session.eval_ui("P2", "skyrimtogether.acceptPartyInvite(1, '1'); 'ok'")
        time.sleep(2.5)

        MS13 = "00039645"
        MQ104 = "0002610C"
        RIFTEN_GATE = "000AA0B3"

        session.db["P2"].call_tool("console", {"command": f"setstage {MS13} 10"})
        session.db["P2"].call_tool("console", {"command": f"setstage {MQ104} 10"})
        time.sleep(2.5)
        p1_after_guest = {"MS13": get_quest_stage(session, "P1", MS13), "MQ104": get_quest_stage(session, "P1", MQ104)}

        session.db["P1"].call_tool("console", {"command": f"setstage {MS13} 20"})
        session.db["P1"].call_tool("console", {"command": f"setstage {MQ104} 20"})
        time.sleep(3.5)
        after_leader = {
            "MS13": {r: get_quest_stage(session, r, MS13) for r in ("P1", "P2")},
            "MQ104": {r: get_quest_stage(session, r, MQ104) for r in ("P1", "P2")},
        }

        riften_before_p2 = get_quest_stage(session, "P2", RIFTEN_GATE)
        session.db["P1"].call_tool("console", {"command": f"setstage {RIFTEN_GATE} 200"})
        time.sleep(2.5)
        riften_after = {r: get_quest_stage(session, r, RIFTEN_GATE) for r in ("P1", "P2")}

        srv_log_q2 = session.read_server_log()
        guest_ms13_rejected = bool(re.search(r"Protagonist mode: ignored quest update from guest.*39645", srv_log_q2, re.I))
        guest_mq104_rejected = bool(re.search(r"Protagonist mode: ignored quest update from guest.*2610c", srv_log_q2, re.I))
        q2 = {
            "p1_after_guest_attempt": p1_after_guest,
            "guest_ms13_rejected": guest_ms13_rejected,
            "guest_mq104_rejected": guest_mq104_rejected,
            "after_leader_advance": after_leader,
            "riften_0xAA0B3_before_p2": riften_before_p2,
            "riften_0xAA0B3_after": riften_after,
            "passed": bool(
                p1_after_guest["MS13"] == 0
                and p1_after_guest["MQ104"] == 0
                and guest_ms13_rejected
                and guest_mq104_rejected
                and after_leader["MS13"] == {"P1": 20, "P2": 20}
                and after_leader["MQ104"]["P1"] >= 20
                and after_leader["MQ104"]["P1"] == after_leader["MQ104"]["P2"]
                and riften_after == {"P1": 200, "P2": 0}
            ),
        }
        session.rec("q2_protagonist_quests_and_riften_gate", **q2)
        summary["tests"]["q2_protagonist_quests_and_riften_gate"] = q2

        # Q3: BleakFallsBarrow01 Dungeon Streaming & Draugr Weapon/Death Parity
        session.db["P1"].call_tool("console", {"command": "coc BleakFallsBarrow01"})
        time.sleep(5.0)
        session.db["P2"].call_tool("console", {"command": "coc BleakFallsBarrow01"})
        time.sleep(6.0)

        session.db["P1"].call_tool("console", {"command": "player.placeatme 0003B548 1"})
        dr_p1 = wait_until(lambda: find_temp_by_base(session, "P1", "3B548"), 15.0, 0.5)
        dr_p2 = wait_until(lambda: find_temp_by_base(session, "P2", "3B548"), 15.0, 0.5)
        q3: dict[str, Any] = {"dr_p1": dr_p1, "dr_p2": dr_p2, "passed": False}
        if dr_p1 and dr_p2:
            time.sleep(2.0)
            s1_live = capture_actor_snapshot(session, "P1", dr_p1)
            s2_live = capture_actor_snapshot(session, "P2", dr_p2)
            live_dist = vec_dist(s1_live.get("ref_pos"), s2_live.get("ref_pos"))
            w1 = (session.db["P1"].papyrus_call("Actor", "GetEquippedWeapon", dr_p1, [False]).get("data") or {}).get("returned")
            w2 = (session.db["P2"].papyrus_call("Actor", "GetEquippedWeapon", dr_p2, [False]).get("data") or {}).get("returned")
            weapons_matched = bool(w1 is not None and w2 is not None and w1 == w2)
            session.db["P1"].papyrus_call("Actor", "Kill", dr_p1, [{"form": "0x14"}])
            time.sleep(4.0)
            s1_dead = capture_actor_snapshot(session, "P1", dr_p1)
            s2_dead = capture_actor_snapshot(session, "P2", dr_p2)
            dead_dist = vec_dist(s1_dead.get("ref_pos"), s2_dead.get("ref_pos"))
            q3 = {
                "dr_p1": dr_p1,
                "dr_p2": dr_p2,
                "live_dist": live_dist,
                "weapons_equipped": {"P1": w1, "P2": w2, "matched": weapons_matched},
                "dead_both": (s1_dead.get("alive") is False and s2_dead.get("alive") is False),
                "dead_dist": dead_dist,
                "passed": bool(
                    live_dist is not None
                    and live_dist < 40.0
                    and weapons_matched
                    and s1_dead.get("alive") is False
                    and s2_dead.get("alive") is False
                    and dead_dist is not None
                    and dead_dist < 25.0
                ),
            }
        session.rec("q3_bleak_falls_draugr_dungeon", **q3)
        summary["tests"]["q3_bleak_falls_draugr_dungeon"] = q3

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
