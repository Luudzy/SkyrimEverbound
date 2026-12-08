"""Offline ENVL tests for log correlation, actor state comparison, and a loopback DevBench stub."""
from __future__ import annotations

from http.server import BaseHTTPRequestHandler, HTTPServer
import json
import math
from pathlib import Path
import threading

import pytest

from envl.correlator import correlate_session
from envl.devbench import DevBenchClient, StateTolerance, compare_actor_states


def test_correlator_matches_exact_production_logs_and_detects_bug04_bug05(tmp_path: Path):
    # Uses exact production strings from CharacterService.cpp:674,1087 and ActorBindingTracker.cpp
    # (hex cookie 1A, "Spawn Request Is summon false" without colon).
    p1_buggy = tmp_path / "p1_buggy.log"
    p2_buggy = tmp_path / "p2_buggy.log"
    p1_buggy.write_text(
        "[2026-12-05 19:51:38.031] [info] [tid 1]  Received for cookie 1A, server id 10000F\n"
        "[2026-12-05 19:51:38.032] [info] [tid 1]  Received local actor, form id: 9B0DD\n"
        "[2026-12-05 19:52:58.873] [info] [tid 1]  Sending death state true for local actor 9B0DD, server id: 10000F, position: (0, 0, 0)\n"
        "[2026-12-05 19:59:59.280] [info] [tid 1]  CharacterSpawnRequest, server id: 8, form id: FF000CF5, dead: false\n"
        "[2026-12-05 19:59:59.282] [info] [tid 1]  CharacterSpawnRequest, server id: 300010, form id: FF000CF5, dead: false\n"
        "[2026-12-05 19:59:59.283] [info] [tid 1]  Spawn Request Is summon false\n",
        encoding="utf-8",
    )
    p2_buggy.write_text(
        "[2026-12-05 19:51:39.000] [info] [tid 2]  CharacterSpawnRequest, server id: 10000F, form id: 9B0DD, dead: false\n"
        "[2026-12-05 19:51:39.001] [info] [tid 2]  Spawn Request Is summon false\n",
        encoding="utf-8",
    )
    bad = correlate_session({"P1": p1_buggy, "P2": p2_buggy})
    classes = {f["defect_class"] for f in bad["findings"]}
    assert "BUG-05-LOST-TEMP-SPAWN" in classes
    assert "BUG-04-MISSING-REMOTE-DEATH-APPLY" in classes
    bug05 = next(f for f in bad["findings"] if f["defect_class"] == "BUG-05-LOST-TEMP-SPAWN")
    assert bug05["evidence"]["collision"]["reused_by_server_id"] == "300010"
    assert bug05["evidence"]["collision"]["delta_ms"] == 2.0

    # Positive control with exact production strings (no colon, full Applying death state format):
    p1_ok = tmp_path / "p1_ok.log"
    p2_ok = tmp_path / "p2_ok.log"
    p1_ok.write_text(
        "[2026-12-06 10:00:00.100] [info] [tid 1]  Sending death state true for local actor 9B0DD, server id: 10000F, position: (0, 0, 0)\n"
        "[2026-12-06 10:00:01.000] [info] [tid 1]  CharacterSpawnRequest, server id: 8, form id: FF000E0A, dead: false\n"
        "[2026-12-06 10:00:01.002] [info] [tid 1]  Spawn Request Is summon false\n",
        encoding="utf-8",
    )
    p2_ok.write_text(
        "[2026-12-06 10:00:00.010] [info] [tid 2]  CharacterSpawnRequest, server id: 10000F, form id: 9B0DD, dead: false\n"
        "[2026-12-06 10:00:00.011] [info] [tid 2]  Spawn Request Is summon false\n"
        "[2026-12-06 10:00:00.140] [info] [tid 2]  Applying death state true to remote actor 9B0DD, server id: 10000F, epoch: 1, binding_gen: 1, physics: 1\n",
        encoding="utf-8",
    )
    good = correlate_session({"P1": p1_ok, "P2": p2_ok})
    assert good["finding_count"] == 0, good["findings"]


def test_correlator_temporal_bug04_late_arrival_removed_and_second_death(tmp_path: Path):
    # Case 1: Late-arrival corpse (owner kills at 10:00:00; peer enters cell at 10:00:50 with dead: true) -> 0 findings (F2).
    p1_late = tmp_path / "p1_late.log"
    p2_late = tmp_path / "p2_late.log"
    p1_late.write_text(
        "[2026-12-06 10:00:00.100] [info] [tid 1]  Sending death state true for local actor 9B0DD, server id: 10000F, position: (0, 0, 0)\n",
        encoding="utf-8",
    )
    p2_late.write_text(
        "[2026-12-06 10:00:50.000] [info] [tid 2]  CharacterSpawnRequest, server id: 10000F, form id: 9B0DD, dead: true\n"
        "[2026-12-06 10:00:50.001] [info] [tid 2]  Spawn Request Is summon false\n",
        encoding="utf-8",
    )
    assert correlate_session({"P1": p1_late, "P2": p2_late})["finding_count"] == 0

    # Case 2: Peer removed actor before owner killed it (out of relevance) -> 0 findings (F2).
    p2_removed = tmp_path / "p2_removed.log"
    p2_removed.write_text(
        "[2026-12-06 09:59:00.000] [info] [tid 2]  CharacterSpawnRequest, server id: 10000F, form id: 9B0DD, dead: false\n"
        "[2026-12-06 09:59:00.001] [info] [tid 2]  Spawn Request Is summon false\n"
        "[2026-12-06 09:59:30.000] [info] [tid 2]  Actor removed, form id: 9B0DD\n",
        encoding="utf-8",
    )
    assert correlate_session({"P1": p1_late, "P2": p2_removed})["finding_count"] == 0

    # Case 3: Repeated death where 1st death applies at 10:00:00 and 2nd death at 10:02:00 is missed -> flagged (F2).
    p1_rep = tmp_path / "p1_rep.log"
    p2_rep = tmp_path / "p2_rep.log"
    p1_rep.write_text(
        "[2026-12-06 10:00:00.100] [info] [tid 1]  Sending death state true for local actor 9B0DD, server id: 10000F, position: (0, 0, 0)\n"
        "[2026-12-06 10:02:00.100] [info] [tid 1]  Sending death state true for local actor 9B0DD, server id: 10000F, position: (0, 0, 0)\n",
        encoding="utf-8",
    )
    p2_rep.write_text(
        "[2026-12-06 09:59:50.000] [info] [tid 2]  CharacterSpawnRequest, server id: 10000F, form id: 9B0DD, dead: false\n"
        "[2026-12-06 09:59:50.001] [info] [tid 2]  Spawn Request Is summon false\n"
        "[2026-12-06 10:00:00.200] [info] [tid 2]  Applying death state true to remote actor 9B0DD, server id: 10000F, physics: 1\n",
        encoding="utf-8",
    )
    rep = correlate_session({"P1": p1_rep, "P2": p2_rep})
    assert rep["finding_count"] == 1
    assert rep["findings"][0]["defect_class"] == "BUG-04-MISSING-REMOTE-DEATH-APPLY"
    assert rep["findings"][0]["evidence"]["owner_line"] == 2

    # Case 4: Missing log path raises FileNotFoundError (F2).
    with pytest.raises(FileNotFoundError):
        correlate_session({"P1": tmp_path / "does_not_exist.log"})


def test_correlator_flags_physics_zero_and_inventory_v7_anomalies(tmp_path: Path):
    p1 = tmp_path / "p1.log"
    p2 = tmp_path / "p2.log"
    p1.write_text(
        "[2026-12-06 10:00:00.100] [info] [tid 1]  Sending death state true for local actor 9B0DD, server id: 10000F, position: (0, 0, 0)\n"
        "[2026-12-06 10:00:01.000] [warning] [tid 1]  The transport refused inventory request 42 for form 14; later inventory requests wait behind it\n"
        "[2026-12-06 10:00:02.000] [error] [tid 1]  Dropped an unstamped inventory change for form 14 (item F, count 5): its producer bypassed InventoryMutation\n"
        "[2026-12-06 10:00:03.000] [info] [tid 1]  Inventory fence: 12 holds (max 40 us, p99 <= 64 us, total 200 us), 2 producer waits (max 250000 us, p99 <= 262144 us, total 250100 us), 1 timeouts\n",
        encoding="utf-8",
    )
    p2.write_text(
        "[2026-12-06 10:00:00.050] [info] [tid 2]  CharacterSpawnRequest, server id: 10000F, form id: 9B0DD, dead: false\n"
        "[2026-12-06 10:00:00.051] [info] [tid 2]  Spawn Request Is summon false\n"
        "[2026-12-06 10:00:00.140] [info] [tid 2]  Applying death state true to remote actor 9B0DD, server id: 10000F, physics: 0\n",
        encoding="utf-8",
    )
    res = correlate_session({"P1": p1, "P2": p2})
    classes = {f["defect_class"] for f in res["findings"]}
    assert "BUG-04-DEATH-NO-PHYSICS" in classes
    assert "INV-V7-INV_UNSTAMPED" in classes
    assert "INV-V7-FENCE-TIMEOUT" in classes
    # Transient refusal is telemetry, not a defect finding (N2).
    assert "INV-V7-INV_REFUSED" not in classes
    assert res["clients"][0]["inventory_refusals_telemetry"] == 1


def test_compare_actor_states_explicit_units_missing_fields_and_nan(tmp_path: Path):
    tol = StateTolerance(position_units=48.0, yaw_degrees=20.0, health_delta=1.0)

    # F3: Degree headings near 0 deg (2.0 vs 5.0 -> 3.0 deg diff) must NOT be misclassified as radians!
    near_zero_deg = compare_actor_states(
        {"alive": True, "loaded3D": True, "position": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 2.0], "health": 40.0},
        {"alive": True, "loaded3D": True, "position": [1.0, 0.0, 0.0], "rotation": [0.0, 0.0, 5.0], "health": 40.0},
        server_id="10000F",
        tol=tol,
        rotation_units="degrees",
    )
    assert near_zero_deg["status"] == "CONVERGED" and near_zero_deg["converged"] is True
    assert near_zero_deg["metrics"]["yaw_delta_deg"] == pytest.approx(3.0)

    # Wrapped degree boundary 355 vs 5 -> 10 deg:
    wrapped = compare_actor_states(
        {"alive": True, "loaded3D": True, "position": [100.0, 200.0, 10.0], "rotation": [0.0, 0.0, 355.0], "health": 40.0},
        {"alive": True, "loaded3D": True, "position": [120.0, 210.0, 10.0], "rotation": [0.0, 0.0, 5.0], "health": 40.5},
        server_id="10000F",
        tol=tol,
        rotation_units="degrees",
    )
    assert wrapped["converged"] is True and wrapped["metrics"]["yaw_delta_deg"] == pytest.approx(10.0)

    # F3: Empty / missing required fields MUST return UNKNOWN and converged=False (never vacuous pass).
    empty = compare_actor_states({}, {}, server_id="10000F", tol=tol)
    assert empty["status"] == "UNKNOWN" and empty["converged"] is False
    assert set(empty["missing_fields"]) == {"alive", "loaded3D", "position", "health"}

    # F3: NaN numeric values must produce explicit divergences, not silent pass.
    nan_case = compare_actor_states(
        {"alive": True, "loaded3D": True, "position": [math.nan, 0.0, 0.0], "rotation": [0.0, 0.0, math.nan], "health": math.nan},
        {"alive": True, "loaded3D": True, "position": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 0.0], "health": 40.0},
        server_id="10000F",
        tol=tol,
    )
    assert nan_case["status"] == "DIVERGED" and nan_case["converged"] is False
    assert {"position", "yaw", "health"}.issubset({d["field"] for d in nan_case["divergences"]})

    # Divergent alive + loaded3D + position + health:
    bad = compare_actor_states(
        {"alive": False, "loaded3D": True, "position": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 10.0], "health": 0.0},
        {"alive": True, "loaded3D": False, "position": [200.0, 0.0, 0.0], "rotation": [0.0, 0.0, 190.0], "health": 31.0},
        server_id="10000F",
        tol=tol,
        rotation_units="degrees",
    )
    assert bad["converged"] is False
    assert {"alive", "loaded3D", "position", "yaw", "health"}.issubset({d["field"] for d in bad["divergences"]})


def test_devbench_client_discovers_runtime_json_and_validates_tool_names(tmp_path: Path):
    seen_paths: list[str] = []

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            seen_paths.append(f"GET {self.path}")
            body = {"plugin": "devbench", "version": "1.39.0", "pid": 1234, "port": self.server.server_port}
            if self.path == "/api/tools":
                body = {"tools": [{"name": "inspect"}, {"name": "papyrus"}]}
            raw = json.dumps(body).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_POST(self):
            seen_paths.append(f"POST {self.path}")
            length = int(self.headers.get("Content-Length", "0"))
            payload = json.loads(self.rfile.read(length).decode("utf-8"))
            raw = json.dumps({"echo": payload, "alive": True, "loaded3D": True}).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def log_message(self, *_args):
            return

    server = HTTPServer(("127.0.0.1", 0), Handler)
    port = server.server_port
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        rt = tmp_path / "Data" / "SKSE" / "Plugins" / "devbench" / "runtime.json"
        rt.parent.mkdir(parents=True)
        rt.write_text(json.dumps({"port": port}), encoding="utf-8")

        client = DevBenchClient.from_game_dir(tmp_path)
        assert client.port == port
        health = client.health()
        assert health["ok"] is True and health["data"]["version"] == "1.39.0"
        tools = client.tools()
        assert tools["ok"] is True and len(tools["data"]["tools"]) == 2
        ref = client.inspect_ref("0x0009B0DD")
        assert ref["ok"] is True and ref["data"]["echo"]["formId"] == "0x0009B0DD"
        pap = client.papyrus_call("Actor", "IsDead", "0x0009B0DD")
        assert pap["ok"] is True and pap["data"]["echo"]["function"] == "IsDead"
        assert "GET /api/health" in seen_paths
        assert "POST /api/tool/inspect" in seen_paths

        # N3: Reject path-traversal tool names.
        with pytest.raises(ValueError):
            client.call_tool("../health", {})
    finally:
        server.shutdown()
        server.server_close()


def test_provision_rejects_protected_paths_and_junction_traversal(tmp_path: Path):
    import subprocess
    from envl.provision import stage_devbench_instance_config

    safe_inst = tmp_path / "inst-p1"
    safe_inst.mkdir()
    res = stage_devbench_instance_config(safe_inst, port=8920)
    assert res["applied"] is True
    assert json.loads((safe_inst / "Data" / "SKSE" / "Plugins" / "devbench" / "config.json").read_text("utf-8"))["port"] == 8920

    # Reject steamapps/common protected directory
    steam_dir = tmp_path / "steamapps" / "common" / "Skyrim Special Edition"
    steam_dir.mkdir(parents=True)
    with pytest.raises(ValueError, match="protected"):
        stage_devbench_instance_config(steam_dir, port=8920)

    # Reject NTFS junction in Data/ pointing outside instance_root (G10 containment)
    escaped_target = tmp_path / "outside-target"
    escaped_target.mkdir()
    junc_inst = tmp_path / "inst-junc"
    junc_inst.mkdir()
    mk = subprocess.run(
        ["cmd", "/c", "mklink", "/J", str(junc_inst / "Data"), str(escaped_target)],
        capture_output=True,
        text=True,
    )
    if mk.returncode == 0:
        with pytest.raises(ValueError, match="symlink/junction"):
            stage_devbench_instance_config(junc_inst, port=8920)
        assert not (escaped_target / "SKSE").exists()


def test_live_harness_verify_instance_isolation_fail_closed(tmp_path: Path):
    from envl.live_harness import LiveSession

    envl_root = tmp_path / "envl"
    for sub in ("server-v1", "bin-v1-p1", "bin-v1-p2", "inst-p1/Data/SKSE/Plugins/devbench", "inst-p2/Data/SKSE/Plugins/devbench"):
        (envl_root / sub).mkdir(parents=True)
    (envl_root / "bin-v1-p1" / "SkyrimTogether.exe").write_bytes(b"stub")
    (envl_root / "bin-v1-p2" / "SkyrimTogether.exe").write_bytes(b"stub")
    (envl_root / "inst-p1/Data/SKSE/Plugins/devbench/config.json").write_text(json.dumps({"port": 8920}), encoding="utf-8")
    (envl_root / "inst-p2/Data/SKSE/Plugins/devbench/config.json").write_text(json.dumps({"port": 8921}), encoding="utf-8")

    sess = LiveSession("TEST-ISO-OK", envl_root=envl_root)
    ok, details = sess.verify_instance_isolation()
    assert ok is True, details

    # Port mismatch in config.json must fail closed
    (envl_root / "inst-p2/Data/SKSE/Plugins/devbench/config.json").write_text(json.dumps({"port": 8920}), encoding="utf-8")
    ok_bad_port, _ = sess.verify_instance_isolation()
    assert ok_bad_port is False

    # External bin path outside envl_root must fail closed
    outside_bin = tmp_path / "outside-bin"
    outside_bin.mkdir()
    (outside_bin / "SkyrimTogether.exe").write_bytes(b"stub")
    sess_esc = LiveSession("TEST-ISO-ESC", envl_root=envl_root, bin_p1=outside_bin)
    ok_esc, _ = sess_esc.verify_instance_isolation()
    assert ok_esc is False

    # Restore valid port, then test identical P1/P2 bin root fails closed
    (envl_root / "inst-p2/Data/SKSE/Plugins/devbench/config.json").write_text(json.dumps({"port": 8921}), encoding="utf-8")
    sess_same = LiveSession("TEST-ISO-SAME", envl_root=envl_root, bin_p2=envl_root / "bin-v1-p1")
    ok_same, details_same = sess_same.verify_instance_isolation()
    assert ok_same is False
    assert details_same["checks"]["distinct_client_roots"]["ok"] is False

    # Intermediate NTFS junction inst-p1/Data/SKSE -> inst-p2/Data/SKSE (cross-instance escape inside envl_root) must fail closed
    import shutil
    import subprocess
    shutil.rmtree(envl_root / "inst-p1/Data/SKSE")
    mk = subprocess.run(
        ["cmd", "/c", "mklink", "/J", str(envl_root / "inst-p1/Data/SKSE"), str(envl_root / "inst-p2/Data/SKSE")],
        capture_output=True,
        text=True,
    )
    if mk.returncode == 0:
        sess_junc = LiveSession("TEST-ISO-JUNC", envl_root=envl_root)
        ok_junc, details_junc = sess_junc.verify_instance_isolation()
        assert ok_junc is False
        assert details_junc["checks"]["P1_devbench_config"]["reparse"] is True


def test_live_harness_close_propagates_client_crash_exit_code(tmp_path: Path):
    from envl.live_harness import LiveSession

    class FakeProc:
        def __init__(self, pid: int, rc: int):
            self.pid = pid
            self._rc = rc
        def poll(self):
            return self._rc
        def wait(self, timeout=None):
            return self._rc
        def terminate(self):
            pass

    envl_root = tmp_path / "envl"
    (envl_root / "bin-v1-p1" / "logs").mkdir(parents=True)
    (envl_root / "bin-v1-p2" / "logs").mkdir(parents=True)
    (envl_root / "server-v1").mkdir(parents=True)
    sess = LiveSession("TEST-CRASH-PROP", envl_root=envl_root)
    sess.started["P1"] = FakeProc(11111, 0)
    sess.started["P2"] = FakeProc(22222, 3221225477)  # 0xC0000005 crash
    assert sess.close(0) == 9


def test_bug05_fault_log_parser_extracts_exact_server_and_temp_form():
    from envl.bug05_spawn_suite import parse_bug05_fault_log

    sample_log = "\n".join([
        "[2026-12-07 01:10:01.100] [warn] [tid 1] [fault] TP_FAULT_LOSE_REMOTE_SPAWN: abandoning remote server=1F form=FF000848 (5 left)",
        "[2026-12-07 01:10:01.101] [warn] [tid 1] Remote spawn of server id 1F (player: true) lost its native actor FF000848 (deleted); deferring.",
        "[2026-12-07 01:10:05.200] [info] [tid 1] CharacterSpawnRequest, server id: 1F, form id: FF000895, dead: false",
        "[2026-12-07 01:10:06.300] [info] [tid 1] CharacterSpawnRequest, server id: 2A, form id: 00013485, dead: false",
    ])
    parsed = parse_bug05_fault_log(sample_log)
    assert len(parsed["consumed_events"]) == 1
    assert parsed["consumed_events"][0]["server_id"] == "1F"
    assert parsed["consumed_events"][0]["form_id"] == "FF000848"
    assert parsed["consumed_events"][0]["remaining"] == 5
    # Non-player static NPC 2A (Delphine 00013485) MUST NOT be included in remote_player_sids
    assert parsed["remote_player_sids"] == ["1F"]


def test_coop_soak_evaluate_passed_uses_exact_schema_keys():
    from envl.v1_coop_soak_suite import evaluate_soak_passed

    base = {
        "phases": {
            "phase_a_qasmoke": {"protagonist_passed": True, "container_passed": True},
            "phase_b_exterior_combat": [{"cycle": 1, "passed": True}, {"cycle": 2, "passed": True}],
            "phase_c_inn_and_reconnect": {"reconnect_passed": True, "p2_old_disconnected": True},
        },
        "soak_health": {"both_alive_end": True, "p1_frame_progress": 1000, "p2_frame_progress": 1000},
    }
    assert evaluate_soak_passed(base) is True

    # Each failing gate must flip evaluate_soak_passed to False
    bad_wolf = json.loads(json.dumps(base))
    bad_wolf["phases"]["phase_b_exterior_combat"][1]["passed"] = False
    assert evaluate_soak_passed(bad_wolf) is False

    bad_disconn = json.loads(json.dumps(base))
    bad_disconn["phases"]["phase_c_inn_and_reconnect"]["p2_old_disconnected"] = False
    assert evaluate_soak_passed(bad_disconn) is False

    bad_stall = json.loads(json.dumps(base))
    bad_stall["soak_health"]["p2_frame_progress"] = 0
    assert evaluate_soak_passed(bad_stall) is False



@pytest.mark.parametrize("run_id", ("../outside", "C:/outside", "run/child", "AUX", "name."))
def test_live_harness_rejects_unsafe_run_ids(tmp_path: Path, run_id: str):
    from envl.live_harness import LiveSession

    root = tmp_path / "envl"
    root.mkdir()
    with pytest.raises(ValueError, match="Invalid ENVL run-id"):
        LiveSession(run_id, envl_root=root)
    assert not list(root.iterdir())


def test_live_harness_reserves_fresh_contained_run_directory(tmp_path: Path):
    from envl.live_harness import LiveSession

    root = tmp_path / "envl"
    root.mkdir()
    with pytest.raises(ValueError, match="escapes"):
        LiveSession("RUN", envl_root=root, out_root=tmp_path / "outside")
    assert not (tmp_path / "outside").exists()

    session = LiveSession("RUN", envl_root=root)
    session.reg_backup.write_bytes(b"previous run")
    with pytest.raises(FileExistsError):
        LiveSession("RUN", envl_root=root)
    assert session.reg_backup.read_bytes() == b"previous run"
    assert not session.evidence_path.exists()


def test_live_harness_rejects_run_output_junction(tmp_path: Path):
    import os
    import subprocess
    from envl.live_harness import LiveSession

    if os.name != "nt":
        pytest.skip("requires an NTFS junction")
    root = tmp_path / "envl"
    root.mkdir()
    outside = tmp_path / "outside"
    outside.mkdir()
    junction = root / "v1-runs"
    subprocess.run(["cmd", "/c", "mklink", "/J", str(junction), str(outside)], check=True, capture_output=True)
    try:
        with pytest.raises(ValueError, match="symlink/junction"):
            LiveSession("RUN", envl_root=root)
        assert not list(outside.iterdir())
    finally:
        junction.rmdir()


def test_live_harness_preflight_refusal_never_imports_stale_backup(tmp_path: Path, monkeypatch):
    from envl import live_harness

    session = live_harness.LiveSession("RUN", envl_root=tmp_path)
    session.reg_backup.write_bytes("Windows Registry Editor Version 5.00\r\n".encode("utf-16"))
    monkeypatch.setattr(live_harness, "tasklist_csv", lambda: '"SkyrimSE.exe","100"')
    monkeypatch.setattr(live_harness, "port_busy", lambda *args, **kwargs: False)

    def fail_if_called(command, **kwargs):
        pytest.fail(f"Preflight refusal must not run a subprocess: {command}")

    monkeypatch.setattr(live_harness.subprocess, "run", fail_if_called)
    assert session.close(session.start()) == 3
    assert "hkcu_restore" not in session.evidence_path.read_text("utf-8")


@pytest.mark.parametrize("mutate_backup", (False, True))
def test_live_harness_restores_only_unchanged_current_export(tmp_path: Path, monkeypatch, mutate_backup: bool):
    from subprocess import CompletedProcess
    from envl import live_harness

    session = live_harness.LiveSession("RUN", envl_root=tmp_path)
    monkeypatch.setattr(live_harness, "tasklist_csv", lambda: "")
    monkeypatch.setattr(live_harness, "port_busy", lambda *args, **kwargs: False)
    monkeypatch.setattr(session, "verify_instance_isolation", lambda: (True, {}))
    imports = []

    def intercept(command, **kwargs):
        if command[:2] == ["reg", "export"]:
            session.reg_backup.write_bytes("Windows Registry Editor Version 5.00\r\n".encode("utf-16"))
        if command[:2] == ["reg", "import"]:
            imports.append(command[2])
        if str(live_harness.SAVES_GUARD) in command:
            # Stop after the registry backup so the test never reaches process startup.
            return CompletedProcess(command, 1, "", "")
        return CompletedProcess(command, 0, "", "")

    monkeypatch.setattr(live_harness.subprocess, "run", intercept)
    assert session.start() != 0
    if mutate_backup:
        session.reg_backup.write_bytes(b"changed after export")
    assert session.close(0) == (9 if mutate_backup else 0)
    assert imports == ([] if mutate_backup else [str(session.reg_backup)])


def test_adr0017_evaluate_conservation_oracle():
    from envl.v1_adr0017_transaction_suite import evaluate_conservation

    # Duplication (1 -> 2) fails closed
    dup = evaluate_conservation(
        p1_before=0, p2_before=0, src_before={"P1": 1, "P2": 1},
        p1_after=1, p2_after=1, src_after={"P1": 0, "P2": 0},
        expected_total=1,
    )
    assert dup["passed"] is False
    assert dup["duplicated"] is True
    assert dup["lost"] is False

    # Conservation (1 -> 1) passes
    ok = evaluate_conservation(
        p1_before=0, p2_before=0, src_before={"P1": 1, "P2": 1},
        p1_after=1, p2_after=0, src_after={"P1": 0, "P2": 0},
        expected_total=1,
    )
    assert ok["passed"] is True
    assert ok["duplicated"] is False
    assert ok["lost"] is False

    # Container divergence between P1 and P2 fails closed
    div = evaluate_conservation(
        p1_before=0, p2_before=0, src_before={"P1": 1, "P2": 1},
        p1_after=1, p2_after=0, src_after={"P1": 0, "P2": 1},
        expected_total=1,
        expected_src_before=1,
    )
    assert div["passed"] is False
    assert div["container_consistent"] is False

    # ENVL-F1: pre-race container divergence (setup never replicated to P2) MUST fail closed
    uncontested = evaluate_conservation(
        p1_before=0, p2_before=0, src_before={"P1": 1, "P2": 0},
        p1_after=1, p2_after=0, src_after={"P1": 0, "P2": 0},
        expected_total=1,
        expected_src_before=1,
    )
    assert uncontested["passed"] is False
    assert uncontested["pre_race_consistent"] is False
