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
