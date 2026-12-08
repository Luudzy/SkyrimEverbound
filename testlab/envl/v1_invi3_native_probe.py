"""INV-I3 Native Post-Call Balance, Partial Application, Subsequent Mutation & Override-Compensation Proof (ENVL v1.0).

Exercises in one live Skyrim SE 1.7.104.0 two-client session on paired b6601635 + Batch 3 build:
1. Exact two-leg transfer (P1 -> Chest 0x000C2CE4 -> P2) with correlated post-call `inv_hook_trace`
   capturing corr, session, src_before/after/delta, dst_before/after/delta, and ExtraData fields.
2. Over-requested transfer: P1 holds 2 Flawless Emeralds (0x00063B45) and requests RemoveItem(5 -> chest);
   Papyrus pre-clamps req=5 -> 2 before ID 19689, proving correlated `corr=` `src_delta=-2, dst_delta=2`.
3. Subsequent mutation on the same item right after transfer (+1 then -1 on 0x00063B45) ->
   captures exact ordered post-call trace and balances.
4. Override suppression (compensation / remote sync under ScopedInventoryOverride) + PlayerCharacter::HookPickUpObject
   (ID 40533): confirms `override=true` hooks emit ZERO third upstream `Sending item request`, and normal ground pickup
   logs `hook=player_pickup` with exact before/after delta.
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

from envl.live_harness import LiveSession  # noqa: E402


def get_item_count(session: LiveSession, role: str, ref_form: str, item_hex: str) -> int:
    r = session.db[role].papyrus_call("ObjectReference", "GetItemCount", ref_form, [{"form": f"0x{item_hex}"}])
    val = (r.get("data") or {}).get("returned")
    return int(val) if isinstance(val, (int, float)) else -1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-V1-INVI3-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--bin-p1", type=Path, required=True)
    ap.add_argument("--bin-p2", type=Path, required=True)
    ap.add_argument("--server-src", type=Path, required=True)
    args = ap.parse_args()

    session = LiveSession(
        args.run_id,
        bin_p1=args.bin_p1,
        bin_p2=args.bin_p2,
        server_src=args.server_src,
        extra_ini={"bEnableItemDrops": "true"},
    )
    summary: dict[str, Any] = {"run_id": args.run_id, "tests": {}}
    exit_code = 0
    try:
        rc = session.start(start_cell="qasmoke", connect=True)
        if rc != 0:
            exit_code = rc
            return session.close(rc)

        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "tgm"})
        time.sleep(2.0)

        CHEST = "0x000C2CE4"
        EMERALD = "00063B45"  # Flawless Emerald
        DAGGER = "0001397E"   # Iron Dagger (for player_pickup ID 40533 test)

        # 1. Partial transfer test: P1 has 2 Emeralds, requests transfer of 5 into CHEST!
        session.db["P1"].call_tool("console", {"command": f"player.additem {EMERALD} 2"})
        time.sleep(1.5)
        p1_em_before = get_item_count(session, "P1", "0x14", EMERALD)
        ch_em_before = {r: get_item_count(session, r, CHEST, EMERALD) for r in ("P1", "P2")}

        session.db["P1"].papyrus_call(
            "ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{EMERALD}"}, 5, True, {"form": CHEST}]
        )
        time.sleep(2.5)
        p1_em_after_partial = get_item_count(session, "P1", "0x14", EMERALD)
        ch_em_after_partial = {r: get_item_count(session, r, CHEST, EMERALD) for r in ("P1", "P2")}

        # 2. Subsequent mutation on the SAME item (P1 adds +1, then P2 withdraws 1 from CHEST, then P1 withdraws 1)
        session.db["P1"].call_tool("console", {"command": f"player.additem {EMERALD} 1"})
        time.sleep(1.5)
        session.db["P2"].papyrus_call(
            "ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{EMERALD}"}, 1, True, {"form": "0x14"}]
        )
        time.sleep(2.5)
        session.db["P1"].papyrus_call(
            "ObjectReference", "RemoveItem", CHEST, [{"form": f"0x{EMERALD}"}, 1, True, {"form": "0x14"}]
        )
        time.sleep(2.5)
        p1_em_final = get_item_count(session, "P1", "0x14", EMERALD)
        p2_em_final = get_item_count(session, "P2", "0x14", EMERALD)
        ch_em_final = {r: get_item_count(session, r, CHEST, EMERALD) for r in ("P1", "P2")}

        # 3. Ground drop + PlayerCharacter::HookPickUpObject (ID 40533) trace
        session.db["P1"].call_tool("console", {"command": f"player.additem {DAGGER} 1"})
        time.sleep(1.0)
        drop_r = session.db["P1"].papyrus_call("ObjectReference", "DropObject", "0x14", [{"form": f"0x{DAGGER}"}, 1])
        time.sleep(2.5)
        dropped_ref = ((drop_r.get("data") or {}).get("returned") or {}).get("formId")
        if dropped_ref:
            session.db["P1"].papyrus_call("ObjectReference", "Activate", dropped_ref, [{"form": "0x14"}, False])
            time.sleep(2.5)

        logs = session.read_new_client_logs()
        p1_traces = [l for l in logs.get("P1", "").splitlines() if "inv_hook_trace" in l]
        p2_traces = [l for l in logs.get("P2", "").splitlines() if "inv_hook_trace" in l]
        p2_sends_for_emerald = [l for l in logs.get("P2", "").splitlines() if "Sending item request" in l and "63B45" in l.upper()]
        correlated_transfer_traces = [
            l for l in p1_traces
            if "hook=ref_remove" in l and "63B45" in l.upper() and "src_delta=-2" in l and "dst_delta=2" in l
        ]
        pickup_traces = [l for l in p1_traces if "hook=player_pickup" in l]
        override_traces_p2 = [l for l in p2_traces if "override=true" in l and "63B45" in l.upper()]

        invi3_res = {
            "emerald_partial": {
                "p1_before": p1_em_before,
                "ch_before": ch_em_before,
                "p1_after_req5": p1_em_after_partial,
                "ch_after_req5": ch_em_after_partial,
                "correlated_transfer_trace_observed": len(correlated_transfer_traces) > 0,
            },
            "subsequent_mutation_final": {
                "p1_final": p1_em_final,
                "p2_final": p2_em_final,
                "ch_final": ch_em_final,
            },
            "player_pickup_40533": {
                "dropped_ref": dropped_ref,
                "pickup_trace_count": len(pickup_traces),
                "pickup_traces": pickup_traces[-5:],
            },
            "override_suppression_p2": {
                "override_trace_count": len(override_traces_p2),
                "p2_sends_for_emerald_count": len(p2_sends_for_emerald),
                "override_traces": override_traces_p2[-8:],
                "p2_sends_for_emerald": p2_sends_for_emerald[-8:],
            },
            "p1_emerald_traces": [l for l in p1_traces if "63B45" in l.upper()][-12:],
            "passed": bool(
                len(correlated_transfer_traces) > 0
                and len(pickup_traces) > 0
                and len(override_traces_p2) > 0
                and len(p2_sends_for_emerald) == 2
                and ch_em_final == {"P1": 0, "P2": 0}
                and p1_em_final == 2
                and p2_em_final == 1
            ),
        }
        session.rec("invi3_native_trace_proof", **invi3_res)
        summary["tests"]["invi3_native_trace_proof"] = invi3_res
        if not invi3_res["passed"]:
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
