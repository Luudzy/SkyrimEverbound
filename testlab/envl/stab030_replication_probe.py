"""RQ/STAB-030: verify root-hit replication of the Bleak Falls lamp and oil chain on two native clients.

One player swings a real melee weapon at the lamp from measured range, so the hit is attributed to the player's own
actor by the engine. The probe then reads the destruction stage of every tracked reference on both clients and the
client logs (environmental_hit send/replay/skip and the opt-in native environment_trace). A missing native hit is
INCONCLUSIVE, never a pass. HTTP success of a call only proves admission; the verdict uses observed state.
"""

from __future__ import annotations

import argparse
import json
import math
import re
import time
from pathlib import Path

from envl.live_harness import LiveSession, vec_dist, wait_until
from envl.stab030_oil_probe import fixture, observe, stage

LAMP = "0x0009B0E2"
OIL = "0x0009B0E0"
LAMP_ID = "0009B0E2"
PLAYER = "0x00000014"
SWORD = "0x00012EB7"
ROLES = ("P1", "P2")
# Seven references take part in the chain (two lamps, five oil pools).
CHAIN = ("0009B0E1", "0009B0E2", "0009B0DE", "0009B0DF", "0009B0E0", "0009B0E3", "0009B0E6")
STAGE_RE = re.compile(r"environment_trace stage .* ref=([0-9A-F]{8}) old=(\d+) current=(\d+)")


def papyrus(session: LiveSession, role: str, script: str, function: str, form: str, args=None) -> dict:
    result = session.db[role].papyrus_call(script, function, form, args)
    if not result.get("ok") or (result.get("data") or {}).get("called") is not True:
        raise RuntimeError(f"{role}: {script}.{function} was not confirmed")
    return result


def sample(session: LiveSession) -> dict:
    out = {}
    for role in ROLES:
        if not session.verify_devbench_pid(role, "replication_sample"):
            raise RuntimeError(f"{role}: unexpected DevBench process")
        observation = observe(session, role, LAMP, OIL)
        out[role] = {"lamp": stage(observation, "lamp_stage"), "oil": stage(observation, "oil_stage")}
    return out


def chain_stages(session: LiveSession, role: str) -> dict[str, int | None]:
    values: dict[str, int | None] = {}
    for ref in CHAIN:
        result = session.db[role].papyrus_call("ObjectReference", "GetCurrentDestructionStage", f"0x{ref}")
        data = result.get("data") or {}
        returned = data.get("returned")
        values[ref] = returned if isinstance(returned, int) else None
    return values


def stage_events(text: str) -> dict[str, list[tuple[int, int]]]:
    events: dict[str, list[tuple[int, int]]] = {}
    for line in text.splitlines():
        match = STAGE_RE.search(line)
        if match:
            events.setdefault(match.group(1), []).append((int(match.group(2)), int(match.group(3))))
    return events


def swing(session: LiveSession, role: str, attempt: int) -> dict:
    exact = fixture(session, role, LAMP, OIL)
    if not exact or exact["player"].get("actor", {}).get("alive") is not True:
        return {"attempt": attempt, "skipped": "fixture or attacker unavailable"}
    lx, ly, _ = exact["lamp"]["position"]
    px, py, pz = exact["player"]["position"]
    dx, dy = px - lx, py - ly
    distance = math.hypot(dx, dy)
    if distance < 1:
        return {"attempt": attempt, "skipped": "attacker on the lamp axis"}
    reach = (62.0, 74.0, 56.0, 68.0)[attempt % 4]
    papyrus(session, role, "ObjectReference", "SetPosition", PLAYER, [lx + reach * dx / distance, ly + reach * dy / distance, pz])
    time.sleep(0.4)
    exact = fixture(session, role, LAMP, OIL)
    if not exact:
        return {"attempt": attempt, "skipped": "fixture lost after positioning"}
    lamp = exact["lamp"]["position"]
    player = exact["player"]["position"]
    measured = vec_dist(player, lamp)
    yaw = math.degrees(math.atan2(lamp[0] - player[0], lamp[1] - player[1]))
    papyrus(session, role, "ObjectReference", "SetAngle", PLAYER, [0.0, 0.0, yaw])
    result = session.db[role].call_tool("papyrus", {
        "action": "call", "script": "Debug", "function": "SendAnimationEvent", "args": [{"form": PLAYER}, "attackStart"],
    })
    admitted = bool(result.get("ok") and (result.get("data") or {}).get("called") is True)
    time.sleep(1.2)
    return {"attempt": attempt, "reach": reach, "distance": measured, "yaw": yaw, "admitted": admitted}


def classify(report: dict) -> str:
    attacker, peer = report["attacker"], report["peer"]
    logs = report["logs"]
    if not all("environment_trace started" in text for text in logs.values()):
        return "INCONCLUSIVE_TRACE_NOT_STARTED"
    if any("event_dropped" in text for text in logs.values()):
        return "INCONCLUSIVE_TRACE_DROPPED"
    if not report["attacker_hit"]:
        return "INCONCLUSIVE_NO_PLAYER_IMPACT"
    if report["before"][attacker]["lamp"] != -1 or report["before"][peer]["lamp"] != -1:
        return "INCONCLUSIVE_BASELINE_NOT_INTACT"
    if not report["sent"]:
        return "FAIL_ROOT_NOT_REPORTED"
    if not report["replayed"]:
        return "FAIL_PEER_DID_NOT_REPLAY"
    final_attacker = report["after"][attacker]
    final_peer = report["after"][peer]
    if (final_peer["lamp"] or -1) < 1 or (final_peer["oil"] or -1) < 1:
        return "FAIL_PEER_CHAIN_NOT_ADVANCED"
    if report["duplicate_stage_events"]:
        return "FAIL_DUPLICATE_STAGE_EVENTS"
    if (final_attacker["lamp"], final_attacker["oil"]) != (final_peer["lamp"], final_peer["oil"]):
        return "FAIL_STAGES_DIFFER"
    return "REPLICATED_ROOT_HIT"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run-id", required=True)
    parser.add_argument("--stage-root", required=True, type=Path, help="staged bin-p1, bin-p2 and server directories")
    parser.add_argument("--attacker", choices=ROLES, default="P2")
    parser.add_argument("--attempts", type=int, default=8)
    args = parser.parse_args()
    peer = "P1" if args.attacker == "P2" else "P2"

    session = LiveSession(
        args.run_id,
        bin_p1=args.stage_root / "bin-p1",
        bin_p2=args.stage_root / "bin-p2",
        server_src=args.stage_root / "server",
        p1_env={"TP_ENVIRONMENT_TRACE": "1"},
        p2_env={"TP_ENVIRONMENT_TRACE": "1"},
        extra_ini={
            "uDifficulty": "4", "bAutoPartyJoin": "true", "bProtagonistMode": "true",
            "bEnablePvp": "false", "bEnableItemDrops": "false",
            "bEnableMiscQuestSync": "false", "bSyncPlayerCalendar": "false",
        },
    )
    report: dict = {"run_id": args.run_id, "attacker": args.attacker, "peer": peer, "attempts": []}
    code = 10
    try:
        code = session.start()
        if code != 0:
            report["verdict"] = "INCONCLUSIVE_PREFLIGHT"
        else:
            for role in ROLES:
                if not session.verify_devbench_pid(role, "replication_fixture"):
                    raise RuntimeError(f"{role}: unexpected DevBench process")
                for command in ("coc BleakFallsBarrow01", "player.moveto 9B0E0"):
                    if not session.db[role].call_tool("console", {"command": command}).get("ok"):
                        raise RuntimeError(f"{role}: {command} rejected")
                    if wait_until(lambda: fixture(session, role, LAMP, OIL), 28.0) is None:
                        raise RuntimeError(f"{role}: exact cell or fixture missing")
            time.sleep(1.0)
            papyrus(session, args.attacker, "ObjectReference", "AddItem", PLAYER, [{"form": SWORD}, 1, True])
            papyrus(session, args.attacker, "Actor", "EquipItem", PLAYER, [{"form": SWORD}, False, True])
            papyrus(session, args.attacker, "Actor", "DrawWeapon", PLAYER)
            time.sleep(1.0)
            report["before"] = sample(session)
            report["before_chain"] = {role: chain_stages(session, role) for role in ROLES}
            session.rec("replication_before", before=report["before"])

            def attacker_hit() -> bool:
                text = session.read_new_client_logs()[args.attacker]
                return any(
                    "environment_trace hit " in line and f"target={LAMP_ID} attacker=00000014 " in line
                    for line in text.splitlines()
                )

            for attempt in range(args.attempts):
                report["attempts"].append(swing(session, args.attacker, attempt))
                if attacker_hit():
                    break

            # Let the whole chain finish on both sides before sampling.
            time.sleep(10.0)
            report["after"] = sample(session)
            report["after_chain"] = {role: chain_stages(session, role) for role in ROLES}

            logs = session.read_new_client_logs()
            report["logs"] = {
                role: "\n".join(line for line in text.splitlines() if " environment_trace " in line or " environmental_hit " in line)
                for role, text in logs.items()
            }
            report["attacker_hit"] = any(
                "environment_trace hit " in line and f"target={LAMP_ID} attacker=00000014 " in line
                for line in logs[args.attacker].splitlines()
            )
            report["sent"] = any(
                "environmental_hit send " in line and f"target={LAMP_ID} " in line for line in logs[args.attacker].splitlines()
            )
            report["replayed"] = any(
                "environmental_hit replay " in line and f"target={LAMP_ID} " in line for line in logs[peer].splitlines()
            )
            report["skipped_on_attacker"] = [
                line for line in logs[args.attacker].splitlines() if "environmental_hit " in line and "skipped" in line
            ]
            events = {role: stage_events(logs[role]) for role in ROLES}
            report["stage_events"] = events
            report["duplicate_stage_events"] = {
                role: {ref: pairs for ref, pairs in per_ref.items() if len(pairs) != len(set(pairs))}
                for role, per_ref in events.items()
                if any(len(pairs) != len(set(pairs)) for pairs in per_ref.values())
            }
            report["verdict"] = classify(report)

            if report["verdict"] == "REPLICATED_ROOT_HIT":
                # Control for idempotence: a second report on the already advanced lamp must not repeat the chain.
                before_second = {role: stage_events(session.read_new_client_logs()[role]) for role in ROLES}
                report["second_hit"] = swing(session, args.attacker, 1)
                time.sleep(6.0)
                after_second = {role: stage_events(session.read_new_client_logs()[role]) for role in ROLES}
                report["second_hit_new_events"] = {
                    role: {ref: pairs[len(before_second[role].get(ref, [])):] for ref, pairs in per_ref.items()
                           if len(pairs) > len(before_second[role].get(ref, []))}
                    for role, per_ref in after_second.items()
                }
                report["second_hit_stages"] = sample(session)
                repeated = {role: events for role, events in report["second_hit_new_events"].items() if events}
                if repeated or report["second_hit_stages"] != report["after"]:
                    report["verdict"] = "FAIL_CHAIN_REPEATED_BY_SECOND_HIT"
            session.rec("replication_result", verdict=report["verdict"])
            if report["verdict"].startswith("INCONCLUSIVE") or report["verdict"].startswith("FAIL"):
                code = 11
            else:
                code = 0
    except Exception as exc:  # noqa: BLE001 - harness boundary, the failure is recorded in the summary
        code = 10
        report.update(verdict="INCONCLUSIVE_SETUP_OR_CALL", error=str(exc))
        session.rec("replication_error", error=str(exc))
    finally:
        try:
            (session.out_dir / "summary.json").write_text(json.dumps(report, indent=2, default=str), encoding="utf-8")
        finally:
            code = session.close(code)
    return code


if __name__ == "__main__":
    raise SystemExit(main())
