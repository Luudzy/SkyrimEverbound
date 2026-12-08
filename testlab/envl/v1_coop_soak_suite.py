"""Extended 2-Client Live Co-op Soak & Native Certification Suite (ENVL v1.0).

Runs a continuous multi-zone live Skyrim SE 1.7.104.0 co-op session (~4 min active gameplay)
with Protagonist Mode ON, measuring RSS/CPU/TPProcess/frame-progression telemetry while executing:
  Phase A (qasmoke): Party formation, Protagonist Mode (MS13 guest block + leader sync), container transfer.
  Phase B (WhiterunExterior01): Two Wolf spawn -> combat -> death -> STAB-026 convergence + corpse loot cycles.
  Phase C (RiverwoodSleepingGiantInn): NPC sync (Delphine, Orgnar) + P2 clean disconnect & reconnect recovery.
  Phase D (Steady-state soak): 60s continuous co-op tick with periodic player movement & telemetry sampling.
  Teardown: Clean qqq exit, orphan TPProcess/Skyrim check, HKCU restore, saves_guard integrity verify.
"""
from __future__ import annotations

import argparse
import csv
import io
import json
import re
import subprocess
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


def sample_process_metrics(pids: dict[str, int]) -> dict[str, Any]:
    """Query live RSS (MB) for P1, P2, Server, and all TPProcess.exe children."""
    r = subprocess.run(
        ["tasklist", "/FO", "CSV", "/NH"],
        capture_output=True,
        text=True,
    )
    by_pid: dict[int, tuple[str, float]] = {}
    tp_procs: list[dict[str, Any]] = []
    for row in csv.reader(io.StringIO(r.stdout)):
        if len(row) < 5:
            continue
        name = row[0]
        try:
            pid = int(row[1])
            mem_kb = float(re.sub(r"[^0-9]", "", row[4]) or "0")
        except ValueError:
            continue
        mem_mb = round(mem_kb / 1024.0, 1)
        by_pid[pid] = (name, mem_mb)
        if name.lower() == "tpprocess.exe":
            tp_procs.append({"pid": pid, "rss_mb": mem_mb})
    out: dict[str, Any] = {
        "tp_process_count": len(tp_procs),
        "tp_process_total_mb": round(sum(p["rss_mb"] for p in tp_procs), 1),
    }
    for label, pid in pids.items():
        info = by_pid.get(pid)
        out[f"{label}_rss_mb"] = info[1] if info else None
    return out


def sample_telemetry(session: LiveSession, phase: str, pids: dict[str, int], start_ts: float) -> dict[str, Any]:
    m = sample_process_metrics(pids)
    frames: dict[str, int | None] = {}
    for role in ("P1", "P2"):
        try:
            h = session.db[role].health()
            frames[role] = (h.get("data") or {}).get("frame")
        except Exception:
            frames[role] = None
    entry = {
        "t_rel_s": round(time.time() - start_ts, 1),
        "phase": phase,
        "frames": frames,
        **m,
    }
    session.rec("soak_telemetry", **entry)
    return entry


def list_temp_actors(session: LiveSession, role: str) -> list[dict[str, Any]]:
    r = session.db[role].call_tool("inspect", {"kind": "refs", "formType": "Actor", "radius": 0, "limit": 120})
    return [ref for ref in (r.get("data") or {}).get("refs") or [] if str(ref.get("formId", "")).upper().startswith("0XFF")]


def find_remote_player(session: LiveSession, role: str) -> str | None:
    for ref in list_temp_actors(session, role):
        fid = str(ref.get("formId", ""))
        b = str((ref.get("base") or {}).get("formId", "")).lower()
        if "00000007" in b or fid.upper().startswith("0XFF"):
            if fid.upper() != "0X00000014":
                return fid
    return None


def get_quest_stage(session: LiveSession, role: str, quest_form: str) -> int | None:
    r = session.db[role].papyrus_call("Quest", "GetStage", quest_form, [])
    val = (r.get("data") or {}).get("returned")
    return int(val) if isinstance(val, (int, float)) else None


def get_item_count(session: LiveSession, role: str, ref_form: str, item_hex: str) -> int:
    r = session.db[role].papyrus_call("ObjectReference", "GetItemCount", ref_form, [{"form": f"0x{item_hex}"}])
    val = (r.get("data") or {}).get("returned")
    return int(val) if isinstance(val, (int, float)) else -1


def evaluate_soak_passed(summary: dict[str, Any]) -> bool:
    """Evaluate strict overall pass/fail across all 4 soak phases using exact emitted schema keys."""
    phases = summary.get("phases") or {}
    phase_a = phases.get("phase_a_qasmoke") or {}
    wolf_list = phases.get("phase_b_exterior_combat")
    phase_c = phases.get("phase_c_inn_and_reconnect") or {}
    soak_health = summary.get("soak_health") or {}
    return bool(
        phase_a.get("protagonist_passed")
        and phase_a.get("container_passed")
        and isinstance(wolf_list, list)
        and len(wolf_list) == 2
        and all(isinstance(c, dict) and c.get("passed") for c in wolf_list)
        and phase_c.get("reconnect_passed")
        and phase_c.get("p2_old_disconnected")
        and soak_health.get("both_alive_end")
        and soak_health.get("p1_frame_progress", 0) > 0
        and soak_health.get("p2_frame_progress", 0) > 0
    )


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-V1-SOAK-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--bin-p1", type=Path, required=True)
    ap.add_argument("--bin-p2", type=Path, required=True)
    ap.add_argument("--server-src", type=Path, required=True)
    ap.add_argument("--steady-seconds", type=int, default=60)
    args = ap.parse_args()

    session = LiveSession(args.run_id, bin_p1=args.bin_p1, bin_p2=args.bin_p2, server_src=args.server_src)
    summary: dict[str, Any] = {"run_id": args.run_id, "phases": {}, "telemetry": []}
    exit_code = 0
    try:
        rc = session.start(start_cell="qasmoke", connect=True)
        if rc != 0:
            exit_code = rc
            return session.close(rc)

        start_ts = time.time()
        pids = {
            "server": session.started["server"].pid,
            "P1": session.started["P1"].pid,
            "P2": session.started["P2"].pid,
        }
        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "tgm"})
        time.sleep(2.0)
        summary["telemetry"].append(sample_telemetry(session, "A_start", pids, start_ts))

        # =========================================================================
        # PHASE A (qasmoke): Party + Protagonist Mode (MS13) + Container Transfer
        # =========================================================================
        session.eval_ui("P1", "skyrimtogether.launchParty('1'); 'launched'")
        time.sleep(2.5)
        MS13 = "0x00039645"
        ms13_init = {r: get_quest_stage(session, r, MS13) for r in ("P1", "P2")}
        session.db["P2"].call_tool("console", {"command": "setstage MS13 10"})
        time.sleep(2.5)
        ms13_guest = {r: get_quest_stage(session, r, MS13) for r in ("P1", "P2")}
        session.db["P1"].call_tool("console", {"command": "setstage MS13 20"})
        time.sleep(3.0)
        ms13_leader = {r: get_quest_stage(session, r, MS13) for r in ("P1", "P2")}

        # Container transfer
        chest = "0x000C2CE4"
        GEM = "00063B47"
        session.db["P1"].call_tool("console", {"command": f"player.additem {GEM} 1"})
        time.sleep(1.0)
        c_pre = {r: get_item_count(session, r, chest, GEM) for r in ("P1", "P2")}
        session.db["P1"].papyrus_call("ObjectReference", "RemoveItem", "0x14", [{"form": f"0x{GEM}"}, 1, True, {"form": chest}])
        time.sleep(2.5)
        c_mid = {r: get_item_count(session, r, chest, GEM) for r in ("P1", "P2")}
        session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", chest, [{"form": f"0x{GEM}"}, 1, True, {"form": "0x14"}])
        time.sleep(2.5)
        c_post = {r: get_item_count(session, r, chest, GEM) for r in ("P1", "P2")}

        summary["phases"]["phase_a_qasmoke"] = {
            "ms13_init": ms13_init,
            "ms13_guest": ms13_guest,
            "ms13_leader": ms13_leader,
            "protagonist_passed": (ms13_guest["P1"] == 0 and ms13_leader["P1"] == 20 and ms13_leader["P2"] == 20),
            "chest_pre": c_pre,
            "chest_mid": c_mid,
            "chest_post": c_post,
            "container_passed": (c_mid["P1"] == c_pre["P1"] + 1 and c_mid["P2"] == c_pre["P2"] + 1 and c_post == c_pre),
        }
        summary["telemetry"].append(sample_telemetry(session, "A_end", pids, start_ts))

        # =========================================================================
        # PHASE B (WhiterunExterior01): 2x Wolf Combat/Death/Convergence/Loot Cycles
        # =========================================================================
        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "cow Tamriel 5 -5"})
        time.sleep(8.0)
        p1_ext_pos = capture_actor_snapshot(session, "P1", "0x14").get("ref_pos")
        if p1_ext_pos:
            session.db["P2"].call_tool(
                "console",
                {"command": f"player.setpos x {p1_ext_pos[0] + 120.0:.1f}; player.setpos y {p1_ext_pos[1]:.1f}; player.setpos z {p1_ext_pos[2] + 5.0:.1f}"},
            )
            time.sleep(2.5)

        wolf_cycles: list[dict[str, Any]] = []
        for idx in (1, 2):
            before_p1 = {str(r.get("formId")) for r in list_temp_actors(session, "P1")}
            before_p2 = {str(r.get("formId")) for r in list_temp_actors(session, "P2")}
            session.db["P1"].call_tool("console", {"command": "player.placeatme 00023ABE 1"})

            w_p1 = wait_until(
                lambda: next((str(r.get("formId")) for r in list_temp_actors(session, "P1") if str(r.get("formId")) not in before_p1), None),
                12.0,
                0.5,
            )
            w_p2 = wait_until(
                lambda: next((str(r.get("formId")) for r in list_temp_actors(session, "P2") if str(r.get("formId")) not in before_p2), None),
                15.0,
                0.5,
            )
            cyc: dict[str, Any] = {"cycle": idx, "wolf_p1": w_p1, "wolf_p2": w_p2}
            if w_p1 and w_p2:
                time.sleep(4.0)  # allow brief live wolf combat/pursuit
                session.db["P1"].papyrus_call("Actor", "Kill", w_p1, [{"form": "0x14"}])
                time.sleep(5.5)  # allow ragdoll settle + STAB-026 convergence
                s1 = capture_actor_snapshot(session, "P1", w_p1)
                s2 = capture_actor_snapshot(session, "P2", w_p2)
                inv1_pre = len((session.db["P1"].inspect_inventory(w_p1).get("data") or {}).get("items") or [])
                inv2_pre = len((session.db["P2"].inspect_inventory(w_p2).get("data") or {}).get("items") or [])
                # Loot Wolf Pelt (0x0003AD74) from P2
                session.db["P2"].papyrus_call("ObjectReference", "RemoveItem", w_p2, [{"form": "0x0003AD74"}, 1, True, {"form": "0x14"}])
                time.sleep(2.0)
                inv1_post = len((session.db["P1"].inspect_inventory(w_p1).get("data") or {}).get("items") or [])
                inv2_post = len((session.db["P2"].inspect_inventory(w_p2).get("data") or {}).get("items") or [])
                cyc.update({
                    "p1_alive": s1.get("alive"),
                    "p2_alive": s2.get("alive"),
                    "ref_dist": vec_dist(s1.get("ref_pos"), s2.get("ref_pos")),
                    "inv_pre": {"P1": inv1_pre, "P2": inv2_pre},
                    "inv_post": {"P1": inv1_post, "P2": inv2_post},
                    "passed": (s1.get("alive") is False and s2.get("alive") is False and (vec_dist(s1.get("ref_pos"), s2.get("ref_pos")) or 999.0) < 35.0),
                })
            wolf_cycles.append(cyc)
            session.rec("soak_wolf_cycle", **cyc)
            summary["telemetry"].append(sample_telemetry(session, f"B_wolf_{idx}", pids, start_ts))
        summary["phases"]["phase_b_exterior_combat"] = wolf_cycles

        # =========================================================================
        # PHASE C (RiverwoodSleepingGiantInn): NPC Sync + P2 Disconnect/Reconnect
        # =========================================================================
        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "coc RiverwoodSleepingGiantInn"})
        wait_until(
            lambda: (
                session.db["P1"].inspect_ref("0x00013485").get("ok")
                and session.db["P2"].inspect_ref("0x00013485").get("ok")
            ),
            35.0,
            1.5,
        )
        time.sleep(5.0)

        npcs_pre: dict[str, Any] = {}
        for name, fid in (("Delphine", "0x00013485"), ("Orgnar", "0x00013486")):
            s1 = capture_actor_snapshot(session, "P1", fid)
            s2 = capture_actor_snapshot(session, "P2", fid)
            npcs_pre[name] = {
                "ref_dist": vec_dist(s1.get("ref_pos"), s2.get("ref_pos")),
                "loaded3D": {"P1": s1.get("loaded3D"), "P2": s2.get("loaded3D")},
            }

        # P2 clean disconnect & reconnect (strict per-player connection ID attribution)
        p1_conn_id = session.client_conn_ids.get("P1")
        p2_conn_id_before = session.client_conn_ids.get("P2")
        before_reconn_ids = set(session.connection_ids())
        session.eval_ui("P2", "skyrimtogether.disconnect('1', ''); 'disc'")
        time.sleep(4.0)
        summary["telemetry"].append(sample_telemetry(session, "C_p2_disconnected", pids, start_ts))
        reconn_expr = f"skyrimtogether.connect('127.0.0.1', {session.server_port}, ''); 'reconn'"
        reconn_eval = session.eval_ui("P2", reconn_expr)
        time.sleep(6.0)
        p2_replicas_after_reconn = list_temp_actors(session, "P2")
        npcs_post: dict[str, Any] = {}
        for name, fid in (("Delphine", "0x00013485"), ("Orgnar", "0x00013486")):
            s1 = capture_actor_snapshot(session, "P1", fid)
            s2 = capture_actor_snapshot(session, "P2", fid)
            npcs_post[name] = {
                "ref_dist": vec_dist(s1.get("ref_pos"), s2.get("ref_pos")),
                "loaded3D": {"P1": s1.get("loaded3D"), "P2": s2.get("loaded3D")},
            }
        conn_ids_after = session.connection_ids()
        new_reconn_ids = sorted(set(conn_ids_after) - before_reconn_ids)
        p2_conn_id_after = new_reconn_ids[-1] if new_reconn_ids else None
        srv_log_reconn = session.read_server_log()
        p2_old_disconnected = bool(
            p2_conn_id_before and re.search(rf"{re.escape(p2_conn_id_before)}.*?(?:disconnect|left|closed)", srv_log_reconn, re.I)
        )
        p1_stayed_connected = bool(
            p1_conn_id and not re.search(rf"{re.escape(p1_conn_id)}.*?(?:disconnect|left|closed)", srv_log_reconn, re.I)
        )
        summary["phases"]["phase_c_inn_and_reconnect"] = {
            "npcs_pre": npcs_pre,
            "reconn_eval": reconn_eval,
            "p1_conn_id": p1_conn_id,
            "p2_conn_id_before": p2_conn_id_before,
            "p2_conn_id_after": p2_conn_id_after,
            "p2_old_disconnected": p2_old_disconnected,
            "p1_stayed_connected": p1_stayed_connected,
            "conn_ids_seen_total": len(conn_ids_after),
            "p2_temp_actors_after_reconn": [r.get("formId") for r in p2_replicas_after_reconn],
            "npcs_post": npcs_post,
            "reconnect_passed": bool(
                p2_conn_id_after
                and p2_conn_id_after != p1_conn_id
                and p2_conn_id_after != p2_conn_id_before
                and p2_old_disconnected
                and p1_stayed_connected
                and len(p2_replicas_after_reconn) >= 1
            ),
        }
        session.rec("soak_phase_c", **summary["phases"]["phase_c_inn_and_reconnect"])
        summary["telemetry"].append(sample_telemetry(session, "C_reconnected", pids, start_ts))

        # =========================================================================
        # PHASE D (Steady-state Co-op Soak with Periodic Telemetry & Movement)
        # =========================================================================
        steps = max(1, args.steady_seconds // 10)
        base_p1 = capture_actor_snapshot(session, "P1", "0x14").get("ref_pos")
        for i in range(steps):
            if base_p1:
                dx = 40.0 if (i % 2 == 0) else -40.0
                session.db["P1"].call_tool(
                    "console",
                    {"command": f"player.setpos x {base_p1[0] + dx:.1f}; player.setpos y {base_p1[1]:.1f}; player.setpos z {base_p1[2]:.1f}"},
                )
            time.sleep(10.0)
            summary["telemetry"].append(sample_telemetry(session, f"D_steady_{i+1}", pids, start_ts))

        # Compute summary soak health
        tels = summary["telemetry"]
        p1_frames = [t["frames"]["P1"] for t in tels if t["frames"]["P1"] is not None]
        p2_frames = [t["frames"]["P2"] for t in tels if t["frames"]["P2"] is not None]
        p1_rss = [t["P1_rss_mb"] for t in tels if t["P1_rss_mb"] is not None]
        p2_rss = [t["P2_rss_mb"] for t in tels if t["P2_rss_mb"] is not None]
        summary["soak_health"] = {
            "duration_s": round(time.time() - start_ts, 1),
            "samples": len(tels),
            "p1_frame_progress": (p1_frames[-1] - p1_frames[0]) if len(p1_frames) >= 2 else 0,
            "p2_frame_progress": (p2_frames[-1] - p2_frames[0]) if len(p2_frames) >= 2 else 0,
            "p1_rss_mb_min_max": [min(p1_rss), max(p1_rss)] if p1_rss else None,
            "p2_rss_mb_min_max": [min(p2_rss), max(p2_rss)] if p2_rss else None,
            "max_tp_process_count": max((t["tp_process_count"] for t in tels), default=0),
            "both_alive_end": (session.started["P1"].poll() is None and session.started["P2"].poll() is None),
        }
        session.rec("soak_health", **summary["soak_health"])

        summary["passed"] = evaluate_soak_passed(summary)
        session.rec("soak_verdict", passed=summary["passed"])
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
