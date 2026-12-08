"""STAB-026 Authoritative Corpse Convergence Experiment (ENVL Phase II).

Reproduces Bandit 000B6CE1 (Embershard Mine exterior) death & ragdoll on two live
Skyrim SE 1.7.104.0 clients (P1 & P2), measures ref/root/pelvis/loot/Search divergence,
and runs controlled convergence probes (SetPosition vs MoveTo) on the remote client
to determine the exact minimal native operation that aligns logical ref, physical
ragdoll, visual body, and loot interaction.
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

from envl.live_harness import LiveSession, find_key_nodes, vec_dist, wait_until  # noqa: E402

BANDIT_FORM = "0x000B6CE1"
BANDIT_HEX_NO_PREFIX = "B6CE1"


def parse_actor_ownership(log_text: str, form_hex: str) -> dict[str, Any]:
    """Parse latest ownership/binding lines for a static form id from a client log."""
    pat = re.compile(rf"0*{re.escape(form_hex)}\b", re.I)
    info: dict[str, Any] = {"role": "unknown", "lines": []}
    for line in log_text.splitlines():
        if not pat.search(line):
            continue
        info["lines"].append(line)
        if re.search(r"Received local actor|Gained ownership|actor_lifecycle event=ownership_gained", line, re.I):
            info["role"] = "owner"
        elif re.search(r"New entity remotely managed|actor_lifecycle event=owner_changed.*owner=remote", line, re.I):
            info["role"] = "remote"
        m_srv = re.search(r"server(?:_id|\s+id)?[=:\s]+([0-9A-Fa-f]+)", line, re.I)
        if m_srv:
            info["server_id"] = m_srv.group(1).upper()
        m_ep = re.search(r"epoch[=:\s]+(\d+)", line, re.I)
        if m_ep:
            info["epoch"] = int(m_ep.group(1))
    info["lines"] = info["lines"][-15:]
    return info


def capture_actor_snapshot(session: LiveSession, role: str, form_id: str) -> dict[str, Any]:
    db = session.db[role]
    ref_r = db.inspect_ref(form_id)
    state_r = db.inspect_state()
    ref_data = ref_r.get("data", {})
    if isinstance(ref_data.get("refs"), list) and ref_data["refs"]:
        ref_obj = ref_data["refs"][0]
    elif isinstance(ref_data.get("ref"), dict):
        ref_obj = ref_data["ref"]
    else:
        ref_obj = ref_data

    actor_sub = ref_obj.get("actor") if isinstance(ref_obj.get("actor"), dict) else {}
    ref_pos = ref_obj.get("position") or ref_obj.get("pos")
    return {
        "ref_ok": ref_r.get("ok"),
        "alive": actor_sub.get("alive", ref_obj.get("alive")),
        "loaded3D": actor_sub.get("loaded3D", ref_obj.get("loaded3D")),
        "health": actor_sub.get("health", ref_obj.get("health")),
        "attackState": actor_sub.get("attackState"),
        "cell": ref_obj.get("cell") or (state_r.get("data", {}).get("cell")),
        "ref_pos": ref_pos,
        "ref_rot": ref_obj.get("rotation") or ref_obj.get("rot"),
        "bounds": ref_obj.get("bounds"),
        "crosshair": state_r.get("data", {}).get("crosshairRef") or state_r.get("data", {}).get("crosshair"),
        "player_pos": state_r.get("data", {}).get("playerPosition") or state_r.get("data", {}).get("position"),
    }


TARGET_NODES = ["NPC Root [Root]", "NPC Pelvis [Pelv]", "NPC COM [COM ]", "NPC Head [Head]"]


def start_node_recording(session: LiveSession, role: str, form_id: str) -> dict[str, Any]:
    return session.db[role].call_tool(
        "record",
        {"action": "start", "nodesFormId": form_id, "nodes": TARGET_NODES, "intervalMs": 100},
    )


def stop_and_parse_node_recording(
    session: LiveSession, role: str, marks_ms: dict[str, float]
) -> dict[str, Any]:
    """Stop the single continuous DevBench node recording and sample node world coords at each named tMs mark."""
    sp = session.db[role].call_tool("record", {"action": "stop"})
    rec_rel = (sp.get("data") or {}).get("path")
    out: dict[str, Any] = {"ok": bool(sp.get("ok")), "path": rec_rel, "marks": {}}
    if not rec_rel:
        out["stop_res"] = sp
        return out
    inst_dir: Path = session.clients[role]["inst"]
    rec_path = Path(rec_rel)
    if not rec_path.is_absolute():
        rec_path = inst_dir / rec_path
    ndjson_path = rec_path.with_suffix(".nodes.ndjson")
    out["ndjson_path"] = str(ndjson_path)
    if not ndjson_path.is_file():
        out["error"] = "ndjson_missing"
        return out
    lines = [l for l in ndjson_path.read_text("utf-8", "replace").splitlines() if l.strip()]
    out["ndjson_lines"] = len(lines)
    if len(lines) < 2:
        return out
    header = json.loads(lines[0])
    names = header.get("nodes", TARGET_NODES)
    frames: list[dict[str, Any]] = []
    for line in lines[1:]:
        try:
            frames.append(json.loads(line))
        except Exception:
            pass
    if not frames:
        return out
    out["duration_ms"] = frames[-1].get("tMs")
    for mark_name, target_ms in marks_ms.items():
        # Find frame with closest tMs
        best = min(frames, key=lambda fr: abs(float(fr.get("tMs", 0)) - target_ms))
        vals = best.get("nodes", [])
        node_map: dict[str, list[float]] = {}
        for name, arr in zip(names, vals):
            if isinstance(arr, list) and len(arr) >= 3:
                node_map[name] = [round(float(arr[0]), 3), round(float(arr[1]), 3), round(float(arr[2]), 3)]
        out["marks"][mark_name] = {
            "target_tMs": round(target_ms, 1),
            "actual_tMs": best.get("tMs"),
            "frame": best.get("frame"),
            "root_pos": node_map.get("NPC Root [Root]"),
            "pelvis_pos": node_map.get("NPC Pelvis [Pelv]"),
            "com_pos": node_map.get("NPC COM [COM ]"),
            "head_pos": node_map.get("NPC Head [Head]"),
        }
    return out


def compare_pair(label: str, p1: dict[str, Any], p2: dict[str, Any]) -> dict[str, Any]:
    ref_d = vec_dist(p1.get("ref_pos"), p2.get("ref_pos"))
    root_d = vec_dist(p1.get("root_pos"), p2.get("root_pos"))
    pelvis_d = vec_dist(p1.get("pelvis_pos"), p2.get("pelvis_pos"))
    dz_ref = (
        round(float(p2["ref_pos"][2]) - float(p1["ref_pos"][2]), 3)
        if p1.get("ref_pos") and p2.get("ref_pos")
        else None
    )
    dz_pelvis = (
        round(float(p2["pelvis_pos"][2]) - float(p1["pelvis_pos"][2]), 3)
        if p1.get("pelvis_pos") and p2.get("pelvis_pos")
        else None
    )
    return {
        "label": label,
        "p1_alive": p1.get("alive"),
        "p2_alive": p2.get("alive"),
        "p1_loaded3D": p1.get("loaded3D"),
        "p2_loaded3D": p2.get("loaded3D"),
        "ref_dist": ref_d,
        "root_dist": root_d,
        "pelvis_dist": pelvis_d,
        "dz_ref_p2_minus_p1": dz_ref,
        "dz_pelvis_p2_minus_p1": dz_pelvis,
        "p1_ref_to_pelvis": p1.get("internal_ref_to_pelvis"),
        "p2_ref_to_pelvis": p2.get("internal_ref_to_pelvis"),
        "p1_ref_pos": p1.get("ref_pos"),
        "p2_ref_pos": p2.get("ref_pos"),
        "p1_pelvis_pos": p1.get("pelvis_pos"),
        "p2_pelvis_pos": p2.get("pelvis_pos"),
    }


def probe_crosshair_at(session: LiveSession, role: str, target_pos: list[float], label: str) -> dict[str, Any]:
    """Place player slightly offset from target_pos and aim camera directly at target_pos to check Search prompt."""
    db = session.db[role]
    x, y, z = float(target_pos[0]), float(target_pos[1]), float(target_pos[2])
    # Place player 70 units away in X, same Z, looking straight at target_pos
    db.call_tool("console", {"command": f"player.setpos x {x + 70.0:.2f}"})
    db.call_tool("console", {"command": f"player.setpos y {y:.2f}"})
    db.call_tool("console", {"command": f"player.setpos z {z + 10.0:.2f}"})
    time.sleep(0.5)
    cam_r = db.call_tool("camera", {"action": "lookAt", "x": x, "y": y, "z": z + 15.0})
    time.sleep(0.5)
    sel_r = db.call_tool("inspect", {"kind": "refs", "selected": True})
    st_r = db.inspect_state()
    return {
        "label": label,
        "aim_pos": [x, y, z],
        "camera_ok": cam_r.get("ok"),
        "selected": sel_r.get("data"),
        "crosshair": st_r.get("data", {}).get("crosshairRef") or st_r.get("data", {}).get("crosshair"),
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-STAB026-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--bin-p1", type=Path, default=None)
    ap.add_argument("--bin-p2", type=Path, default=None)
    ap.add_argument("--server-src", type=Path, default=None)
    ap.add_argument("--skip-probes", action="store_true", help="Only reproduce & measure (for validating a C++ fix)")
    args = ap.parse_args()

    session = LiveSession(
        args.run_id,
        bin_p1=args.bin_p1,
        bin_p2=args.bin_p2,
        server_src=args.server_src,
    )
    summary: dict[str, Any] = {"run_id": args.run_id, "target_form": BANDIT_FORM}
    exit_code = 0
    try:
        rc = session.start(start_cell="qasmoke", connect=True)
        if rc != 0:
            return session.close(rc)

        # God mode on disposable qasmoke characters so bandit doesn't interrupt measurement
        for role in ("P1", "P2"):
            session.db[role].call_tool("console", {"command": "tgm"})

        # Load Embershard Mine exterior (Tamriel 2, -15) first so non-persistent Bandit 000B6CE1 loads, then moveto it.
        # P1 goes first to establish clean P1 ownership of 000B6CE1, then P2 joins.
        def wait_bandit_loaded(role: str) -> Any:
            return wait_until(
                lambda: (
                    lambda r: r
                    if r.get("ok") and (r.get("data", {}).get("loaded3D") or r.get("data", {}).get("position") or r.get("data", {}).get("ref") or r.get("data", {}).get("refs"))
                    else None
                )(session.db[role].inspect_ref(BANDIT_FORM)),
                60.0,
                1.5,
            )

        session.rec("cow_p1", res=session.db["P1"].call_tool("console", {"command": "cow Tamriel 2 -15"}))
        b1 = wait_bandit_loaded("P1")
        session.rec("bandit_loaded_p1", ok=bool(b1), raw=(b1 or {}).get("data"))
        session.rec("teleport_p1_to_bandit", res=session.db["P1"].call_tool("console", {"command": f"player.moveto {BANDIT_HEX_NO_PREFIX}"}))
        time.sleep(5.0)

        session.rec("cow_p2", res=session.db["P2"].call_tool("console", {"command": "cow Tamriel 2 -15"}))
        b2 = wait_bandit_loaded("P2")
        session.rec("bandit_loaded_p2", ok=bool(b2), raw=(b2 or {}).get("data"))
        session.rec("teleport_p2_to_bandit", res=session.db["P2"].call_tool("console", {"command": f"player.moveto {BANDIT_HEX_NO_PREFIX}"}))
        # Wait until BOTH P1 and P2 have loaded3D == True for 000B6CE1
        wait_until(
            lambda: capture_actor_snapshot(session, "P1", BANDIT_FORM).get("loaded3D")
            and capture_actor_snapshot(session, "P2", BANDIT_FORM).get("loaded3D"),
            30.0,
            1.0,
        )
        time.sleep(3.0)

        # Determine who owns 000B6CE1 from client logs
        logs = session.read_new_client_logs()
        own_p1 = parse_actor_ownership(logs["P1"], BANDIT_HEX_NO_PREFIX)
        own_p2 = parse_actor_ownership(logs["P2"], BANDIT_HEX_NO_PREFIX)
        owner = "P1" if own_p1["role"] == "owner" else ("P2" if own_p2["role"] == "owner" else "P1")
        remote = "P2" if owner == "P1" else "P1"
        summary["ownership"] = {"P1": own_p1, "P2": own_p2, "resolved_owner": owner, "resolved_remote": remote}
        session.rec("ownership_resolved", owner=owner, remote=remote, p1=own_p1, p2=own_p2)

        # Start ONE continuous DevBench node recording on both P1 and P2 across the whole experiment
        rec_t0: dict[str, float] = {}
        marks: dict[str, dict[str, float]] = {"P1": {}, "P2": {}}
        for role in ("P1", "P2"):
            r_st = start_node_recording(session, role, BANDIT_FORM)
            rec_t0[role] = time.time()
            session.rec("node_record_start", role=role, res=r_st)
        time.sleep(1.0)

        def mark(name: str) -> None:
            now_t = time.time()
            for r in ("P1", "P2"):
                marks[r][name] = (now_t - rec_t0[r]) * 1000.0

        # Pre-death baseline + inventory
        mark("pre_death")
        pre_p1 = capture_actor_snapshot(session, "P1", BANDIT_FORM)
        pre_p2 = capture_actor_snapshot(session, "P2", BANDIT_FORM)
        inv_pre_p1 = session.db["P1"].inspect_inventory(BANDIT_FORM).get("data", {})
        inv_pre_p2 = session.db["P2"].inspect_inventory(BANDIT_FORM).get("data", {})
        pre_cmp = compare_pair("pre_death", pre_p1, pre_p2)
        summary["pre_death"] = {"comparison": pre_cmp, "p1": pre_p1, "p2": pre_p2}
        summary["inventory_pre_counts"] = {
            "P1": len(inv_pre_p1.get("items", inv_pre_p1.get("entries", []))),
            "P2": len(inv_pre_p2.get("items", inv_pre_p2.get("entries", []))),
        }
        session.rec("pre_death_snapshot", **pre_cmp, inv_counts=summary["inventory_pre_counts"])

        # Authoritative Kill on OWNER
        kill_r = session.db[owner].papyrus_call("Actor", "Kill", BANDIT_FORM, [{"form": "0x14"}])
        session.rec("owner_kill", owner=owner, res=kill_r)
        if not kill_r.get("ok"):
            kill_c = session.db[owner].call_tool("console", {"command": f"prid {BANDIT_HEX_NO_PREFIX}; kill 14"})
            session.rec("owner_kill_console_fallback", owner=owner, res=kill_c)

        # Time series sampling post-death (lightweight ref polls during fall)
        timeline: list[dict[str, Any]] = []
        for dt in (0.5, 2.0, 4.5, 6.5):
            time.sleep(dt if not timeline else (dt - timeline[-1]["t_s"]))
            s1 = capture_actor_snapshot(session, "P1", BANDIT_FORM)
            s2 = capture_actor_snapshot(session, "P2", BANDIT_FORM)
            cmp = compare_pair(f"post_death_{dt:.1f}s", s1, s2)
            cmp["t_s"] = dt
            timeline.append(cmp)
            session.rec("post_death_sample", **cmp)
        summary["post_death_timeline"] = timeline

        mark("settled_before_probes")
        settled_owner = capture_actor_snapshot(session, owner, BANDIT_FORM)
        settled_remote = capture_actor_snapshot(session, remote, BANDIT_FORM)
        settled_cmp = compare_pair(
            "settled_before_probes",
            settled_owner if owner == "P1" else settled_remote,
            settled_remote if owner == "P1" else settled_owner,
        )
        session.rec("settled_before_probes", **settled_cmp)
        summary["settled_before_probes"] = {
            "owner": settled_owner,
            "remote": settled_remote,
            "comparison": settled_cmp,
        }

        owner_target = settled_owner.get("ref_pos")
        if not args.skip_probes and owner_target:
            ox, oy, oz = [float(v) for v in owner_target]
            if settled_remote.get("ref_pos"):
                ch_rem_ref = probe_crosshair_at(session, remote, settled_remote["ref_pos"], "remote_ref_before")
                session.rec("crosshair_probe", **ch_rem_ref)

            # PROBE 1: Level A — Papyrus ObjectReference.SetPosition on REMOTE to owner's settled position
            p1_setpos = session.db[remote].papyrus_call(
                "ObjectReference", "SetPosition", BANDIT_FORM, [ox, oy, oz]
            )
            time.sleep(2.0)
            mark("after_probe1_SetPosition")
            after_setpos_o = capture_actor_snapshot(session, owner, BANDIT_FORM)
            after_setpos_r = capture_actor_snapshot(session, remote, BANDIT_FORM)
            cmp_setpos = compare_pair(
                "after_probe1_SetPosition",
                after_setpos_o if owner == "P1" else after_setpos_r,
                after_setpos_r if owner == "P1" else after_setpos_o,
            )
            session.rec("probe1_SetPosition", call=p1_setpos, **cmp_setpos)
            summary["probe1_SetPosition"] = {"call": p1_setpos, "comparison": cmp_setpos, "remote": after_setpos_r}

            # PROBE 2: Level A/B — MoveTo via Papyrus ObjectReference.MoveTo on REMOTE
            session.db[remote].call_tool("console", {"command": f"player.setpos x {ox:.2f}"})
            session.db[remote].call_tool("console", {"command": f"player.setpos y {oy:.2f}"})
            session.db[remote].call_tool("console", {"command": f"player.setpos z {oz:.2f}"})
            time.sleep(0.5)
            p2_moveto = session.db[remote].papyrus_call(
                "ObjectReference", "MoveTo", BANDIT_FORM, [{"form": "0x14"}, 0.0, 0.0, 15.0, False]
            )
            time.sleep(0.3)
            session.db[remote].call_tool("console", {"command": f"player.setpos x {ox + 90.0:.2f}"})
            time.sleep(2.5)
            mark("after_probe2_MoveTo")
            after_moveto_o = capture_actor_snapshot(session, owner, BANDIT_FORM)
            after_moveto_r = capture_actor_snapshot(session, remote, BANDIT_FORM)
            cmp_moveto = compare_pair(
                "after_probe2_MoveTo",
                after_moveto_o if owner == "P1" else after_moveto_r,
                after_moveto_r if owner == "P1" else after_moveto_o,
            )
            ch_after_moveto = probe_crosshair_at(session, remote, owner_target, "owner_target_after_MoveTo")
            session.rec("probe2_MoveTo", call=p2_moveto, **cmp_moveto, crosshair=ch_after_moveto)
            summary["probe2_MoveTo"] = {
                "call": p2_moveto,
                "comparison": cmp_moveto,
                "remote": after_moveto_r,
                "crosshair": ch_after_moveto,
            }

        # Stop continuous node recording ONCE and compare Root/Pelvis/COM/Head across P1 & P2 at each mark
        node_traces: dict[str, Any] = {}
        for role in ("P1", "P2"):
            node_traces[role] = stop_and_parse_node_recording(session, role, marks[role])
            session.rec("node_record_stop", role=role, ok=node_traces[role].get("ok"), lines=node_traces[role].get("ndjson_lines"), path=node_traces[role].get("ndjson_path"))
        node_comparisons: dict[str, Any] = {}
        for mark_name in marks["P1"]:
            m1 = (node_traces["P1"].get("marks") or {}).get(mark_name) or {}
            m2 = (node_traces["P2"].get("marks") or {}).get(mark_name) or {}
            node_comparisons[mark_name] = {
                "root_dist": vec_dist(m1.get("root_pos"), m2.get("root_pos")),
                "pelvis_dist": vec_dist(m1.get("pelvis_pos"), m2.get("pelvis_pos")),
                "head_dist": vec_dist(m1.get("head_pos"), m2.get("head_pos")),
                "p1_root": m1.get("root_pos"),
                "p2_root": m2.get("root_pos"),
                "p1_pelvis": m1.get("pelvis_pos"),
                "p2_pelvis": m2.get("pelvis_pos"),
                "p1_head": m1.get("head_pos"),
                "p2_head": m2.get("head_pos"),
            }
            session.rec("node_comparison", mark=mark_name, **node_comparisons[mark_name])
        summary["node_traces"] = node_traces
        summary["node_comparisons"] = node_comparisons

        # Check inventory integrity post-death & post-probes
        inv_post_p1 = session.db["P1"].inspect_inventory(BANDIT_FORM).get("data", {})
        inv_post_p2 = session.db["P2"].inspect_inventory(BANDIT_FORM).get("data", {})
        summary["inventory_post_counts"] = {
            "P1": len(inv_post_p1.get("items", inv_post_p1.get("entries", []))),
            "P2": len(inv_post_p2.get("items", inv_post_p2.get("entries", []))),
        }
        session.rec("inventory_post", counts=summary["inventory_post_counts"])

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
