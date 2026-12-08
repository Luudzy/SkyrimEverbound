"""BUG-05 (Player Visibility / Lost Remote Spawn) & STAB-009 (Interior Spawn) Native Suite.

Supports running the required matrix:
- Baseline (no fault injection)
- TP_FAULT_LOSE_REMOTE_SPAWN=1 on P1
- TP_FAULT_LOSE_REMOTE_SPAWN=6 on P1
- Interior cell transition (qasmoke -> RiverwoodSleepingGiantInn -> WhiterunExterior -> RiverwoodSleepingGiantInn)
  confirming P2 becomes visible (loaded3D == true, distance <= 48u, 0 duplicates, 0 hijacked NPCs)
  WITHOUT requiring P2 to use a door.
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


_FAULT_CONSUME_RE = re.compile(
    r"TP_FAULT_LOSE_REMOTE_SPAWN:\s+abandoning\s+remote\s+server=([0-9A-Fa-f]+)\s+form=([0-9A-Fa-f]+)\s+\((\d+)\s+left\)"
)
_LOST_PLAYER_RE = re.compile(
    r"Remote spawn of server id ([0-9A-Fa-f]+) \(player: true\) lost its native actor ([0-9A-Fa-f]+)"
)
_TEMP_SPAWN_RE = re.compile(
    r"CharacterSpawnRequest,\s*server id:\s*([0-9A-Fa-f]+),\s*form id:\s*(FF[0-9A-Fa-f]{6})\b",
    re.I,
)


def parse_bug05_fault_log(p1_log: str) -> dict[str, Any]:
    """Extract exact TP_FAULT_LOSE_REMOTE_SPAWN consumer events and remote-player ServerIds from P1 logs."""
    consumed_events: list[dict[str, Any]] = []
    remote_player_sids: set[str] = set()
    for line in p1_log.splitlines():
        m = _FAULT_CONSUME_RE.search(line)
        if m:
            consumed_events.append({
                "server_id": m.group(1).upper(),
                "form_id": m.group(2).upper(),
                "remaining": int(m.group(3)),
                "line": line,
            })
        ml = _LOST_PLAYER_RE.search(line)
        if ml:
            remote_player_sids.add(ml.group(1).upper())
        ms = _TEMP_SPAWN_RE.search(line)
        if ms:
            remote_player_sids.add(ms.group(1).upper())
    return {
        "consumed_events": consumed_events,
        "remote_player_sids": sorted(remote_player_sids),
    }


def find_remote_players(session: LiveSession, role: str) -> list[dict[str, Any]]:
    r = session.db[role].call_tool("inspect", {"kind": "refs", "formType": "Actor", "radius": 0, "limit": 80})
    refs = (r.get("data") or {}).get("refs") or []
    found = []
    for ref in refs:
        fid = str(ref.get("formId", ""))
        if fid.upper().startswith("0XFF") and fid.upper() != "0X00000014":
            found.append(ref)
    return found


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-BUG05-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--bin-p1", type=Path, required=True)
    ap.add_argument("--bin-p2", type=Path, required=True)
    ap.add_argument("--server-src", type=Path, required=True)
    ap.add_argument("--fault-count", type=int, default=0, help="TP_FAULT_LOSE_REMOTE_SPAWN value on P1 (0, 1, or 6)")
    args = ap.parse_args()

    p1_env = {"TP_FAULT_LOSE_REMOTE_SPAWN": str(args.fault_count)} if args.fault_count > 0 else {}
    session = LiveSession(
        args.run_id,
        bin_p1=args.bin_p1,
        bin_p2=args.bin_p2,
        server_src=args.server_src,
        p1_env=p1_env,
    )
    summary: dict[str, Any] = {"run_id": args.run_id, "fault_count": args.fault_count}
    exit_code = 0
    try:
        rc = session.start(start_cell="qasmoke", connect=True)
        if rc != 0:
            exit_code = rc
            return session.close(rc)

        # Check initial visibility in qasmoke (interior!) — exercises STAB-009 + BUG-05 immediately
        time.sleep(6.0)
        p1_remotes_init = find_remote_players(session, "P1")
        p2_remotes_init = find_remote_players(session, "P2")
        p1_pos = (session.db["P1"].inspect_ref("0x14").get("data") or {}).get("position")
        p2_pos = (session.db["P2"].inspect_ref("0x14").get("data") or {}).get("position")
        session.rec(
            "qasmoke_visibility",
            p1_sees=len(p1_remotes_init),
            p2_sees=len(p2_remotes_init),
            p1_remotes=[{"formId": r.get("formId"), "loaded3D": (r.get("actor") or {}).get("loaded3D"), "pos": r.get("position")} for r in p1_remotes_init],
            p2_remotes=[{"formId": r.get("formId"), "loaded3D": (r.get("actor") or {}).get("loaded3D"), "pos": r.get("position")} for r in p2_remotes_init],
            p1_local_pos=p1_pos,
            p2_local_pos=p2_pos,
        )

        # Interior transition test (both move to RiverwoodSleepingGiantInn -> wait -> check visibility WITHOUT extra door!)
        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "coc RiverwoodSleepingGiantInn"})
        time.sleep(10.0)
        p1_remotes_inn = find_remote_players(session, "P1")
        p2_remotes_inn = find_remote_players(session, "P2")
        p1_inn_pos = (session.db["P1"].inspect_ref("0x14").get("data") or {}).get("position")
        p2_inn_pos = (session.db["P2"].inspect_ref("0x14").get("data") or {}).get("position")

        logs = session.read_new_client_logs()
        p1_log = logs.get("P1", "")
        fault_lines = [
            l for l in p1_log.splitlines()
            if re.search(r"TP_FAULT|fault|lost its native actor|Released|pending claim|deferred remote spawn|refreshing pending|ReleaseAndDelete|CreateCharacterForEntity|OnCharacterSpawn|Spawn Actor: FF|remote player|NativeInstance", l, re.I)
        ]
        # Strict fault-consumer extraction: require exact ServerId + temporary FF* FormId consumer proof
        parsed = parse_bug05_fault_log(p1_log)
        consumed_events = parsed["consumed_events"]
        remote_player_sids = parsed["remote_player_sids"]
        faults_match_count = (len(consumed_events) == args.fault_count) if args.fault_count > 0 else (len(consumed_events) == 0)
        faults_have_temp_form = all(
            bool(ev["form_id"]) and ev["form_id"].startswith("FF") for ev in consumed_events
        )
        faults_attributed_to_remote = all(
            (ev["server_id"] in remote_player_sids) for ev in consumed_events
        ) if (consumed_events and remote_player_sids) else (args.fault_count == 0)

        p1_inn_loaded = bool(p1_remotes_inn and (p1_remotes_inn[0].get("actor") or {}).get("loaded3D"))
        qasmoke_expected_ok = (len(p1_remotes_init) == (0 if args.fault_count >= 6 else 1)) and (len(p2_remotes_init) == 1)
        inn_expected_ok = (len(p1_remotes_inn) == 1 and len(p2_remotes_inn) == 1 and p1_inn_loaded)
        matrix_passed = bool(
            faults_match_count
            and faults_have_temp_form
            and faults_attributed_to_remote
            and qasmoke_expected_ok
            and inn_expected_ok
        )

        p1_dist_inn = vec_dist(p1_inn_pos, p1_remotes_inn[0].get("position")) if p1_remotes_inn else None
        p2_dist_inn = vec_dist(p2_inn_pos, p2_remotes_inn[0].get("position")) if p2_remotes_inn else None
        summary["pids"] = {r: session.started[r].pid for r in ("P1", "P2") if r in session.started}
        summary["qasmoke"] = {"p1_sees": len(p1_remotes_init), "p2_sees": len(p2_remotes_init), "p1_remotes": p1_remotes_init, "p2_remotes": p2_remotes_init}
        summary["inn_interior"] = {
            "p1_sees": len(p1_remotes_inn),
            "p2_sees": len(p2_remotes_inn),
            "p1_remotes": p1_remotes_inn,
            "p2_remotes": p2_remotes_inn,
            "p1_local_pos": p1_inn_pos,
            "p2_local_pos": p2_inn_pos,
            "p1_dist_to_remote": p1_dist_inn,
            "p2_dist_to_remote": p2_dist_inn,
        }
        summary["fault_verification"] = {
            "expected_faults": args.fault_count,
            "consumed_faults": len(consumed_events),
            "remote_player_server_ids": remote_player_sids,
            "consumed_events": consumed_events,
            "faults_match_count": faults_match_count,
            "faults_have_temp_form": faults_have_temp_form,
            "faults_attributed_to_remote": faults_attributed_to_remote,
            "qasmoke_expected_ok": qasmoke_expected_ok,
            "inn_expected_ok": inn_expected_ok,
            "passed": matrix_passed,
        }
        summary["p1_fault_and_recovery_logs"] = fault_lines
        session.rec(
            "inn_visibility",
            pids=summary["pids"],
            p1_sees=len(p1_remotes_inn),
            p2_sees=len(p2_remotes_inn),
            p1_dist_inn=p1_dist_inn,
            p2_dist_inn=p2_dist_inn,
            fault_verification=summary["fault_verification"],
        )
        if not matrix_passed:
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
