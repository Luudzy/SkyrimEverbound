"""Observe the Bleak Falls oil fixture on both clients after controlled lamp damage.

This is a native destruction control. It does not simulate a confirmed arrow impact.
A missing native observation is inconclusive, including an unsupported Papyrus call.
"""

from __future__ import annotations

import argparse
import json
import math
import time
from pathlib import Path

from envl.live_harness import LiveSession, wait_until


def observe(session: LiveSession, role: str, lamp: str, pool: str) -> dict:
    db = session.db[role]
    return {
        "lamp": db.inspect_ref(lamp),
        "oil_pool": db.inspect_ref(pool),
        "lamp_stage": db.papyrus_call("ObjectReference", "GetCurrentDestructionStage", lamp),
        "oil_stage": db.papyrus_call("ObjectReference", "GetCurrentDestructionStage", pool),
        "player_health": db.papyrus_call("Actor", "GetActorValue", "0x14", ["Health"]),
        "hazards": db.call_tool("inspect", {"kind": "refs", "formType": "Hazard", "radius": 900, "limit": 32}),
    }


def exact_ref(result: dict, form_id: str, base_id: str | None = None) -> dict | None:
    if not result.get("ok"):
        return None
    refs = (result.get("data") or {}).get("refs") or []
    for ref in refs:
        if str(ref.get("formId")).lower() != form_id.lower():
            continue
        if base_id and str((ref.get("base") or {}).get("formId")).lower() != base_id.lower():
            continue
        if (ref.get("cell") or {}).get("formId") != "0x000371DE":
            continue
        pos = ref.get("position")
        if isinstance(pos, list) and len(pos) == 3 and all(
            isinstance(value, (int, float)) and math.isfinite(value) for value in pos
        ):
            return ref
    return None


def fixture(session: LiveSession, role: str, lamp: str, pool: str) -> dict | None:
    db = session.db[role]
    target = exact_ref(db.inspect_ref(lamp), lamp, "0x00090EFC")
    oil = exact_ref(db.inspect_ref(pool), pool, "0x000862CC")
    player = exact_ref(db.inspect_ref("0x00000014"), "0x00000014")
    if target is None or oil is None or player is None:
        return None
    distance = math.dist(player["position"], oil["position"])
    return {"lamp": target, "pool": oil, "player": player, "distance_to_pool": distance}


def stage(observation: dict, key: str) -> int | None:
    call = observation[key]
    data = call.get("data") or {}
    value = data.get("returned")
    return value if call.get("ok") and data.get("called") and type(value) is int else None


def classify(result: dict) -> str:
    trigger = result["damage_call"]
    if not trigger.get("ok") or not (trigger.get("data") or {}).get("called"):
        return "INCONCLUSIVE_TRIGGER"
    # Compare only the queried lamp and oil references. A coincident player HP loss is not attribution.
    traces = {}
    for role in ("P1", "P2"):
        samples = [result["before"][role]]
        samples.extend(item for item in result["observations"] if item["role"] == role)
        traces[role] = [[stage(item, key) for item in samples] for key in ("lamp_stage", "oil_stage")]
    result["stage_traces"] = traces
    if any(value is None for traces_per_role in traces.values() for trace in traces_per_role for value in trace):
        return "INCONCLUSIVE_STAGE_READ"
    if any(trace[0] != -1 for traces_per_role in traces.values() for trace in traces_per_role):
        return "INCONCLUSIVE_BASELINE"
    attacker = result["attacker"]
    peer = "P2" if attacker == "P1" else "P1"
    if not all(any(value >= 1 for value in trace[1:]) for trace in traces[attacker]):
        return "INCONCLUSIVE_LOCAL_ACTIVATION"
    if all(all(value == -1 for value in trace[1:]) for trace in traces[peer]):
        return "REPRODUCED_STAGE_DIVERGENCE"
    if all(any(value >= 1 for value in trace[1:]) for trace in traces[peer]):
        return "BOTH_REACHED_ACTIVE_STAGE"
    return "PARTIAL_PEER_TRANSITION"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run-id", required=True)
    parser.add_argument("--bin-p1", required=True, type=Path)
    parser.add_argument("--bin-p2", required=True, type=Path)
    parser.add_argument("--server-src", required=True, type=Path)
    parser.add_argument("--role", choices=("P1", "P2"), default="P1")
    parser.add_argument("--lamp", default="0x0009B0E2")
    parser.add_argument("--pool", default="0x0009B0E0")
    args = parser.parse_args()

    session = LiveSession(
        args.run_id,
        bin_p1=args.bin_p1,
        bin_p2=args.bin_p2,
        server_src=args.server_src,
        extra_ini={"bAutoPartyJoin": "true"},
    )
    result = {
        "run_id": args.run_id,
        "mode": "papyrus-destruction-control",
        "attacker": args.role,
        "lamp": args.lamp,
        "pool": args.pool,
        "observations": [],
    }
    exit_code = 0
    try:
        exit_code = session.start(start_cell="qasmoke", connect=True)
        if exit_code != 0:
            result["verdict"] = "INCONCLUSIVE_PREFLIGHT"
            return session.close(exit_code)

        result["fixture"] = {}
        for role in ("P1", "P2"):
            if not session.verify_devbench_pid(role, "oil_relocation"):
                raise RuntimeError(f"{role}: DevBench PID mismatch")
            db = session.db[role]
            if not db.call_tool("console", {"command": "coc BleakFallsBarrow01"}).get("ok"):
                raise RuntimeError(f"{role}: coc was rejected")
            if wait_until(lambda: fixture(session, role, args.lamp, args.pool), 35.0) is None:
                raise RuntimeError(f"{role}: cell or exact fixture not observed")
            if not db.call_tool("console", {"command": f"player.moveto {args.pool.removeprefix('0x')}"}).get("ok"):
                raise RuntimeError(f"{role}: moveto was rejected")

        for role in ("P1", "P2"):
            observed = wait_until(
                lambda: observed if (observed := fixture(session, role, args.lamp, args.pool))
                and observed["distance_to_pool"] <= 64 else None,
                20.0,
            )
            if observed is None or not session.verify_devbench_pid(role, "oil_before_trigger"):
                raise RuntimeError(f"{role}: fixture distance or DevBench PID not confirmed")
            result["fixture"][role] = observed

        result["before"] = {role: observe(session, role, args.lamp, args.pool) for role in ("P1", "P2")}
        for role, observation in result["before"].items():
            if any(stage(observation, key) != -1 for key in ("lamp_stage", "oil_stage")):
                raise RuntimeError(f"{role}: fixture is not at the observed intact baseline")
        session.rec("oil_control_before", lamp=args.lamp, pool=args.pool,
                    distances={role: value["distance_to_pool"] for role, value in result["fixture"].items()})
        activation_time = time.monotonic()
        result["damage_call"] = session.db[args.role].papyrus_call(
            "ObjectReference", "DamageObject", args.lamp, [100.0]
        )
        session.rec("oil_control_trigger", role=args.role, result=result["damage_call"])
        for min_elapsed in (0, 1, 4, 10):
            time.sleep(max(0.0, activation_time + min_elapsed - time.monotonic()))
            for role in ("P1", "P2"):
                result["observations"].append(
                    {"role": role, "elapsed": time.monotonic() - activation_time,
                     **observe(session, role, args.lamp, args.pool)}
                )
        result["verdict"] = classify(result)
        session.rec("oil_control_verdict", verdict=result["verdict"], traces=result.get("stage_traces"))
        if result["verdict"].startswith("INCONCLUSIVE"):
            exit_code = 11
    except Exception as exc:
        session.rec("oil_control_error", error=str(exc))
        result["verdict"] = "INCONCLUSIVE_SETUP_OR_OBSERVATION"
        result["error"] = str(exc)
        exit_code = 10
    finally:
        try:
            (session.out_dir / "summary.json").write_text(
                json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8"
            )
        finally:
            exit_code = session.close(exit_code)
    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
