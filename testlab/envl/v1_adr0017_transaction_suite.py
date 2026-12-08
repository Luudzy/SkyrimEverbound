"""Live Skyrim SE 1.7.104.0 ADR-0017 / P-INV-2 Transactional Inventory Certification Suite (ENVL v1.0).

Executes the full Section 4 native inventory conservation matrix with an independent conservation oracle:
1. S1a (P-INV-2 Concurrent 1-Ruby Withdraw, P1+P2 barrier): chest 1 -> total must remain 1 (zero duplication).
2. S1b (P-INV-2 Concurrent 1-Sapphire Withdraw, reversed order P2+P1): chest 1 -> total must remain 1.
3. S2  (Concurrent 2-Diamond Withdraw): chest 2, both take 1 -> 1/1 split, total must remain 2.
4. S3  (Concurrent Opposite-Direction Transfers): P1 withdraws 1 while P2 deposits 1 -> total must remain 4.
5. S4  (Over-requested transfer + subsequent mutation on same item): P1 req=5 on 2 Emeralds + add +1 + P2 take 1 -> total 3.
6. S5  (Corpse Simultaneous 1-Item Loot): dead Wolf (00023ABE) with 1 Wolf Pelt (0003AD74), P1+P2 concurrent loot -> total 1.
7. S6  (Equip/Unequip + Consume + P2 Reconnect parity): counts conserved across reconnect, zero duplicate ops.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
import threading
import time
from pathlib import Path
from typing import Any

ENVL_DIR = Path(__file__).resolve().parent
TESTLAB_DIR = ENVL_DIR.parent
if str(TESTLAB_DIR) not in sys.path:
    sys.path.insert(0, str(TESTLAB_DIR))

from envl.live_harness import LiveSession, wait_until  # noqa: E402

CHEST = "0x000C2CE4"
RUBY = "00063B44"
SAPPHIRE = "00063B43"
DIAMOND = "00063B47"
GARNET = "00063B42"
EMERALD = "00063B45"
WOLF_PELT = "0003AD74"
DAGGER = "0001397E"
POTION = "0003EADE"


def get_item_count(session: LiveSession, role: str, ref_form: str, item_hex: str) -> int:
    r = session.db[role].papyrus_call("ObjectReference", "GetItemCount", ref_form, [{"form": f"0x{item_hex}"}])
    val = (r.get("data") or {}).get("returned")
    return int(val) if isinstance(val, (int, float)) else -1


def find_temp_wolf(session: LiveSession, role: str) -> str | None:
    r = session.db[role].call_tool("inspect", {"kind": "refs", "formType": "Actor", "radius": 3000, "limit": 80})
    for ref in (r.get("data") or {}).get("refs") or []:
        fid = str(ref.get("formId", ""))
        b = str((ref.get("base") or {}).get("formId", ""))
        if fid.upper().startswith("0XFF") and "23ABE" in b.upper():
            return fid
    return None


def barrier_concurrent_calls(call_a, call_b, *, reverse_start: bool = False) -> tuple[Any, Any]:
    barrier = threading.Barrier(2)
    results: list[Any] = [None, None]

    def worker(idx: int, fn) -> None:
        barrier.wait()
        results[idx] = fn()

    t0 = threading.Thread(target=worker, args=(0, call_a))
    t1 = threading.Thread(target=worker, args=(1, call_b))
    if reverse_start:
        t1.start()
        t0.start()
    else:
        t0.start()
        t1.start()
    t0.join(timeout=20.0)
    t1.join(timeout=20.0)
    return results[0], results[1]


def evaluate_conservation(
    *,
    p1_before: int,
    p2_before: int,
    src_before: dict[str, int],
    p1_after: int,
    p2_after: int,
    src_after: dict[str, int],
    expected_total: int,
    expected_src_before: int | None = None,
) -> dict[str, Any]:
    p1_delta = p1_after - p1_before
    p2_delta = p2_after - p2_before
    pre_race_consistent = (
        src_before["P1"] == src_before["P2"]
        and src_before["P1"] >= 0
        and (expected_src_before is None or src_before["P1"] == expected_src_before)
    )
    src_consistent = src_after["P1"] == src_after["P2"]
    total_from_p1_view = p1_after + p2_after + src_after["P1"]
    total_from_p2_view = p1_after + p2_after + src_after["P2"]
    conserved = (
        pre_race_consistent
        and src_consistent
        and total_from_p1_view == expected_total
        and total_from_p2_view == expected_total
        and p1_after >= 0
        and p2_after >= 0
        and src_after["P1"] >= 0
    )
    return {
        "before": {"P1": p1_before, "P2": p2_before, "container": src_before},
        "after": {"P1": p1_after, "P2": p2_after, "container": src_after},
        "deltas": {"P1": p1_delta, "P2": p2_delta},
        "expected_total": expected_total,
        "observed_total_p1_view": total_from_p1_view,
        "observed_total_p2_view": total_from_p2_view,
        "pre_race_consistent": pre_race_consistent,
        "container_consistent": src_consistent,
        "duplicated": total_from_p1_view > expected_total or total_from_p2_view > expected_total,
        "lost": total_from_p1_view < expected_total or total_from_p2_view < expected_total,
        "passed": conserved,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-V1-ADR0017-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--bin-p1", type=Path, required=True)
    ap.add_argument("--bin-p2", type=Path, required=True)
    ap.add_argument("--server-src", type=Path, required=True)
    ap.add_argument("--require-v7", action="store_true", default=True)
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

        srv_init = session.read_server_log()
        proto_matches = re.findall(r"protocol\s+(\d+)\s+capabilities\s+(0x[0-9a-fA-F]+)\s+negotiated\s+(0x[0-9a-fA-F]+)", srv_init)
        negotiated = [{"protocol": int(p), "capabilities": c.lower(), "negotiated": n.lower()} for p, c, n in proto_matches]
        summary["negotiated_protocols"] = negotiated
        v7_ok = len(negotiated) >= 2 and all(
            entry["protocol"] >= 7 and (int(entry["negotiated"], 16) & 0x40) != 0 for entry in negotiated
        )
        summary["tests"]["s0_protocol_v7_negotiation"] = {"negotiated": negotiated, "passed": bool(v7_ok or not args.require_v7)}
        session.rec("protocol_negotiation", negotiated=negotiated, v7_ok=v7_ok)

        # S1a: Concurrent 1-Ruby Withdraw (P1+P2 barrier, chest=1 -> total=1)
        session.db["P1"].call_tool("console", {"command": f"player.additem {RUBY} 1"})
        time.sleep(1.0)
        session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{RUBY}"}, 1, True, {"form": CHEST}])
        time.sleep(2.5)
        s1a_p1_b = get_item_count(session, "P1", "0x14", RUBY)
        s1a_p2_b = get_item_count(session, "P2", "0x14", RUBY)
        s1a_ch_b = {r: get_item_count(session, r, CHEST, RUBY) for r in ("P1", "P2")}
        barrier_concurrent_calls(
            lambda: session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{RUBY}"}, 1, True, {"form": "0x14"}]),
            lambda: session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{RUBY}"}, 1, True, {"form": "0x14"}]),
            reverse_start=False,
        )
        time.sleep(3.5)
        s1a = evaluate_conservation(
            p1_before=s1a_p1_b,
            p2_before=s1a_p2_b,
            src_before=s1a_ch_b,
            p1_after=get_item_count(session, "P1", "0x14", RUBY),
            p2_after=get_item_count(session, "P2", "0x14", RUBY),
            src_after={r: get_item_count(session, r, CHEST, RUBY) for r in ("P1", "P2")},
            expected_total=s1a_p1_b + s1a_p2_b + s1a_ch_b["P1"],
            expected_src_before=1,
        )
        s1a["passed"] = bool(s1a["passed"] and (s1a["deltas"]["P1"] + s1a["deltas"]["P2"] == 1) and s1a["after"]["container"] == {"P1": 0, "P2": 0})
        session.rec("s1a_concurrent_1_ruby", **s1a)
        summary["tests"]["s1a_concurrent_1_ruby"] = s1a

        # S1b: Concurrent 1-Sapphire Withdraw (reversed order P2+P1, chest=1 -> total=1)
        session.db["P2"].call_tool("console", {"command": f"player.additem {SAPPHIRE} 1"})
        time.sleep(1.0)
        session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{SAPPHIRE}"}, 1, True, {"form": CHEST}])
        time.sleep(2.5)
        s1b_p1_b = get_item_count(session, "P1", "0x14", SAPPHIRE)
        s1b_p2_b = get_item_count(session, "P2", "0x14", SAPPHIRE)
        s1b_ch_b = {r: get_item_count(session, r, CHEST, SAPPHIRE) for r in ("P1", "P2")}
        barrier_concurrent_calls(
            lambda: session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{SAPPHIRE}"}, 1, True, {"form": "0x14"}]),
            lambda: session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{SAPPHIRE}"}, 1, True, {"form": "0x14"}]),
            reverse_start=True,
        )
        time.sleep(3.5)
        s1b = evaluate_conservation(
            p1_before=s1b_p1_b,
            p2_before=s1b_p2_b,
            src_before=s1b_ch_b,
            p1_after=get_item_count(session, "P1", "0x14", SAPPHIRE),
            p2_after=get_item_count(session, "P2", "0x14", SAPPHIRE),
            src_after={r: get_item_count(session, r, CHEST, SAPPHIRE) for r in ("P1", "P2")},
            expected_total=s1b_p1_b + s1b_p2_b + s1b_ch_b["P1"],
            expected_src_before=1,
        )
        s1b["passed"] = bool(s1b["passed"] and (s1b["deltas"]["P1"] + s1b["deltas"]["P2"] == 1) and s1b["after"]["container"] == {"P1": 0, "P2": 0})
        session.rec("s1b_concurrent_1_sapphire_reversed", **s1b)
        summary["tests"]["s1b_concurrent_1_sapphire_reversed"] = s1b

        # S2: Concurrent 2-Diamond Withdraw (chest=2 -> 1/1 split, total=2)
        session.db["P1"].call_tool("console", {"command": f"player.additem {DIAMOND} 2"})
        time.sleep(1.0)
        session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{DIAMOND}"}, 2, True, {"form": CHEST}])
        time.sleep(2.5)
        s2_p1_b = get_item_count(session, "P1", "0x14", DIAMOND)
        s2_p2_b = get_item_count(session, "P2", "0x14", DIAMOND)
        s2_ch_b = {r: get_item_count(session, r, CHEST, DIAMOND) for r in ("P1", "P2")}
        barrier_concurrent_calls(
            lambda: session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{DIAMOND}"}, 1, True, {"form": "0x14"}]),
            lambda: session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{DIAMOND}"}, 1, True, {"form": "0x14"}]),
        )
        time.sleep(3.5)
        s2 = evaluate_conservation(
            p1_before=s2_p1_b,
            p2_before=s2_p2_b,
            src_before=s2_ch_b,
            p1_after=get_item_count(session, "P1", "0x14", DIAMOND),
            p2_after=get_item_count(session, "P2", "0x14", DIAMOND),
            src_after={r: get_item_count(session, r, CHEST, DIAMOND) for r in ("P1", "P2")},
            expected_total=s2_p1_b + s2_p2_b + s2_ch_b["P1"],
            expected_src_before=2,
        )
        s2["passed"] = bool(s2["passed"] and s2["deltas"]["P1"] == 1 and s2["deltas"]["P2"] == 1)
        session.rec("s2_concurrent_2_diamonds_split", **s2)
        summary["tests"]["s2_concurrent_2_diamonds_split"] = s2

        # S3: Concurrent Opposite-Direction Transfers (P1 withdraws 1, P2 deposits 1)
        session.db["P1"].call_tool("console", {"command": f"player.additem {GARNET} 2"})
        session.db["P2"].call_tool("console", {"command": f"player.additem {GARNET} 2"})
        time.sleep(1.5)
        session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{GARNET}"}, 2, True, {"form": CHEST}])
        time.sleep(2.5)
        s3_p1_b = get_item_count(session, "P1", "0x14", GARNET)
        s3_p2_b = get_item_count(session, "P2", "0x14", GARNET)
        s3_ch_b = {r: get_item_count(session, r, CHEST, GARNET) for r in ("P1", "P2")}
        barrier_concurrent_calls(
            lambda: session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{GARNET}"}, 1, True, {"form": "0x14"}]),
            lambda: session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{GARNET}"}, 1, True, {"form": CHEST}]),
        )
        time.sleep(3.5)
        s3 = evaluate_conservation(
            p1_before=s3_p1_b,
            p2_before=s3_p2_b,
            src_before=s3_ch_b,
            p1_after=get_item_count(session, "P1", "0x14", GARNET),
            p2_after=get_item_count(session, "P2", "0x14", GARNET),
            src_after={r: get_item_count(session, r, CHEST, GARNET) for r in ("P1", "P2")},
            expected_total=s3_p1_b + s3_p2_b + s3_ch_b["P1"],
            expected_src_before=2,
        )
        session.rec("s3_concurrent_opposite_directions", **s3)
        summary["tests"]["s3_concurrent_opposite_directions"] = s3

        # S4: Over-requested Transfer + Subsequent Mutation on Same Item
        session.db["P1"].call_tool("console", {"command": f"player.additem {EMERALD} 2"})
        time.sleep(1.0)
        session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{EMERALD}"}, 5, True, {"form": CHEST}])
        time.sleep(2.0)
        session.db["P1"].call_tool("console", {"command": f"player.additem {EMERALD} 1"})
        time.sleep(1.5)
        session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{EMERALD}"}, 1, True, {"form": "0x14"}])
        time.sleep(2.5)
        s4_p1 = get_item_count(session, "P1", "0x14", EMERALD)
        s4_p2 = get_item_count(session, "P2", "0x14", EMERALD)
        s4_ch = {r: get_item_count(session, r, CHEST, EMERALD) for r in ("P1", "P2")}
        s4 = {
            "P1": s4_p1,
            "P2": s4_p2,
            "container": s4_ch,
            "total": s4_p1 + s4_p2 + s4_ch["P1"],
            "passed": bool(s4_p1 == 1 and s4_p2 == 1 and s4_ch == {"P1": 1, "P2": 1}),
        }
        session.rec("s4_over_request_and_subsequent_mutation", **s4)
        summary["tests"]["s4_over_request_and_subsequent_mutation"] = s4

        # S5: Corpse Simultaneous 1-Item Loot (Dead Wolf Pelt 0003AD74)
        session.db["P1"].call_tool("console", {"command": "player.placeatme 00023ABE 1"})
        w_p1 = wait_until(lambda: find_temp_wolf(session, "P1"), 15.0, 0.5)
        w_p2 = wait_until(lambda: find_temp_wolf(session, "P2"), 15.0, 0.5)
        s5: dict[str, Any] = {"w_p1": w_p1, "w_p2": w_p2, "passed": False}
        if w_p1 and w_p2:
            session.db["P1"].papyrus_call("Actor", "Kill", w_p1, [{"form": "0x14"}])
            time.sleep(4.0)
            s5_p1_b = get_item_count(session, "P1", "0x14", WOLF_PELT)
            s5_p2_b = get_item_count(session, "P2", "0x14", WOLF_PELT)
            s5_c_b = {"P1": get_item_count(session, "P1", w_p1, WOLF_PELT), "P2": get_item_count(session, "P2", w_p2, WOLF_PELT)}
            barrier_concurrent_calls(
                lambda: session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", w_p1, [{"form": f"0x{WOLF_PELT}"}, 1, True, {"form": "0x14"}]),
                lambda: session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", w_p2, [{"form": f"0x{WOLF_PELT}"}, 1, True, {"form": "0x14"}]),
            )
            time.sleep(3.5)
            s5 = evaluate_conservation(
                p1_before=s5_p1_b,
                p2_before=s5_p2_b,
                src_before=s5_c_b,
                p1_after=get_item_count(session, "P1", "0x14", WOLF_PELT),
                p2_after=get_item_count(session, "P2", "0x14", WOLF_PELT),
                src_after={"P1": get_item_count(session, "P1", w_p1, WOLF_PELT), "P2": get_item_count(session, "P2", w_p2, WOLF_PELT)},
                expected_total=s5_p1_b + s5_p2_b + s5_c_b["P1"],
                expected_src_before=1,
            )
            s5["passed"] = bool(s5["passed"] and (s5["deltas"]["P1"] + s5["deltas"]["P2"] == 1) and s5["after"]["container"] == {"P1": 0, "P2": 0})
            s5["w_p1"] = w_p1
            s5["w_p2"] = w_p2
        session.rec("s5_corpse_concurrent_1_pelt", **s5)
        summary["tests"]["s5_corpse_concurrent_1_pelt"] = s5

        # S6: Equip/Unequip + Consume + P2 Reconnect Conservation
        session.db["P1"].call_tool("console", {"command": f"player.additem {DAGGER} 1"})
        session.db["P1"].call_tool("console", {"command": f"player.additem {POTION} 1"})
        time.sleep(1.5)
        session.db["P1"].papyrus_call("Actor", "EquipItem", "0x14", [{"form": f"0x{DAGGER}"}, False, True])
        time.sleep(0.8)
        eq_on_raw = (session.db["P1"].papyrus_call("Actor", "IsEquipped", "0x14", [{"form": f"0x{DAGGER}"}]).get("data") or {}).get("returned")
        session.db["P1"].papyrus_call("Actor", "UnequipItem", "0x14", [{"form": f"0x{DAGGER}"}, False, True])
        time.sleep(0.8)
        eq_off_raw = (session.db["P1"].papyrus_call("Actor", "IsEquipped", "0x14", [{"form": f"0x{DAGGER}"}]).get("data") or {}).get("returned")
        pot_b = get_item_count(session, "P1", "0x14", POTION)
        session.db["P1"].papyrus_call("Actor", "EquipItem", "0x14", [{"form": f"0x{POTION}"}, False, True])
        time.sleep(1.5)
        pot_a = get_item_count(session, "P1", "0x14", POTION)

        before_ids = set(session.connection_ids())
        session.eval_ui("P2", "skyrimtogether.disconnect('1'); 'disconn'")
        time.sleep(3.5)
        session.eval_ui("P2", f"skyrimtogether.connect('127.0.0.1', {session.server_port}, ''); 'reconn'")
        reconn_ids = wait_until(lambda: (lambda ids: ids if len(set(ids) - before_ids) >= 1 else None)(session.connection_ids()), 20.0, 0.5)
        time.sleep(4.0)
        ch_em_reconn = {r: get_item_count(session, r, CHEST, EMERALD) for r in ("P1", "P2")}
        dup_ops = session.read_server_log().count("Ignored duplicate inventory operation")
        s6 = {
            "equip_unequip": {"equipped": eq_on_raw, "unequipped": (eq_off_raw is False)},
            "potion_consume": {"before": pot_b, "after": pot_a},
            "reconnected": bool(reconn_ids),
            "chest_emerald_after_reconnect": ch_em_reconn,
            "dup_ops": dup_ops,
            "passed": bool(
                eq_on_raw is True
                and eq_off_raw is False
                and bool(reconn_ids)
                and pot_b >= 1
                and pot_a == pot_b - 1
                and ch_em_reconn == {"P1": 1, "P2": 1}
                and dup_ops == 0
            ),
        }
        session.rec("s6_equip_consume_reconnect", **s6)
        summary["tests"]["s6_equip_consume_reconnect"] = s6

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
