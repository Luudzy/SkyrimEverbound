"""Short server soak test (Item 8, 4 clients for 15s with hold + churn and graceful /quit)."""
from pathlib import Path
import subprocess
import sys
import time

import pytest

TESTLAB_ROOT = Path(__file__).resolve().parents[1]
if str(TESTLAB_ROOT) not in sys.path:
    sys.path.insert(0, str(TESTLAB_ROOT))

from lab.server import DedicatedServer  # noqa: E402
from scripts import server_soak  # noqa: E402
from scripts.server_soak import HEADLESS, run_soak, sample_replication_stats  # noqa: E402


@pytest.mark.server
def test_server_soak_2_clients_stateful_15s(env, run_dir, report):
    """2 simultaneous clients (1 steady hold + 1 stateful churn cycling valid/inventory/dynamic/epoch) for 15s
    with RSS, private memory, thread, and Windows handle bounds."""
    if not env.server_exe:
        pytest.skip("BLOCKED: server not built")
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built")

    result = run_soak(
        clients=2,
        hold_clients=1,
        duration=15.0,
        interval=1.0,
        max_rss_growth_mib=64.0,
        max_threads=64,
        max_handles_growth=256,
        client_timeout_ms=8000,
        pause_ms=150,
        churn_modes=("valid", "inv-origin-converge", "dup-assign-dynamic", "stale-epoch-events"),
        run_dir=run_dir / "soak-2x15s-stateful",
        recovery_s=5.0,
        sample_entities=True,
        sample_allocator=True,
    )
    report.add(
        "server-soak-2x15s-stateful",
        result["status"],
        {
            "cycles_ok": result["cycles"]["ok"],
            "cycles_failed": result["cycles"]["failed"],
            "cycles_by_mode": result["cycles"]["by_mode"],
            "shutdown_notices_grace_500": result["hold_clients"]["shutdown_notices_grace_500"],
            "parse_errors": result["server"]["parse_errors"],
            "rss_growth_mib": result["resources"]["rss_growth_mib"],
            "private_growth_mib": result["resources"]["private_growth_mib"],
            "threads_max": result["resources"]["threads_max"],
            "handles_growth": result["resources"]["handles_growth"],
            "quit_exit_code": result["server"]["quit_exit_code"],
        },
        f"2 clients (1 hold + 1 stateful churn) for 15s: {result['status']}",
    )
    assert result["status"] == "PASS", f"2-client stateful soak failed: {result['failures']}"
    heap = result["resources"]["allocator_default_heap"]
    assert set(heap) == {"baseline", "workload", "after_churn"}
    for sample in heap.values():
        assert sample["areas"] > 0
        assert sample["used_blocks"] > 0
        assert 0 < sample["used_block_bytes"] <= sample["committed_bytes"] <= sample["reserved_bytes"]
    entities = result["resources"]["entities"]
    assert entities["baseline"]["players"] == 0
    assert entities["after_churn"]["players"] == 1
    for field in ("live", "actors", "objects", "inventories"):
        assert entities["after_churn"][field] == entities["baseline"][field], entities


@pytest.mark.server
def test_server_soak_4_clients_15s(env, run_dir, report):
    if not env.server_exe:
        pytest.skip("BLOCKED: server not built")
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built")

    result = run_soak(
        clients=4,
        duration=15.0,
        interval=1.0,
        max_rss_growth_mib=64.0,
        max_threads=64,
        max_handles_growth=256,
        run_dir=run_dir / "soak-4x15s",
    )
    report.add(
        "server-soak-4x15s",
        result["status"],
        {
            "cycles_ok": result["cycles"]["ok"],
            "cycles_failed": result["cycles"]["failed"],
            "shutdown_notices_grace_500": result["hold_clients"]["shutdown_notices_grace_500"],
            "parse_errors": result["server"]["parse_errors"],
            "rss_growth_mib": result["resources"]["rss_growth_mib"],
            "private_growth_mib": result["resources"]["private_growth_mib"],
            "threads_max": result["resources"]["threads_max"],
            "handles_growth": result["resources"]["handles_growth"],
            "quit_exit_code": result["server"]["quit_exit_code"],
        },
        f"4 clients (2 hold + 2 churn) for 15s: {result['status']}",
    )
    assert result["status"] == "PASS", f"soak failed: {result['failures']}"


@pytest.mark.server
def test_server_soak_8_players_mixed_workload_20s(env, run_dir, report):
    """8 simultaneous clients (3 steady hold + 5 mixed gameplay churn workers) for 20s with RSS, private memory,
    thread, and Windows handle instrumentation."""
    if not env.server_exe:
        pytest.skip("BLOCKED: server not built")
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built")

    result = run_soak(
        clients=8,
        hold_clients=3,
        duration=20.0,
        interval=1.0,
        max_rss_growth_mib=64.0,
        max_threads=64,
        max_handles_growth=256,
        client_timeout_ms=8000,
        pause_ms=150,
        churn_modes=("valid", "dup-assign-dynamic", "stale-epoch-events"),
        run_dir=run_dir / "soak-8x20s-mixed",
    )
    report.add(
        "server-soak-8x20s-mixed",
        result["status"],
        {
            "cycles_ok": result["cycles"]["ok"],
            "cycles_failed": result["cycles"]["failed"],
            "cycles_by_mode": result["cycles"]["by_mode"],
            "shutdown_notices_grace_500": result["hold_clients"]["shutdown_notices_grace_500"],
            "parse_errors": result["server"]["parse_errors"],
            "rss_growth_mib": result["resources"]["rss_growth_mib"],
            "private_growth_mib": result["resources"]["private_growth_mib"],
            "threads_max": result["resources"]["threads_max"],
            "handles_growth": result["resources"]["handles_growth"],
            "quit_exit_code": result["server"]["quit_exit_code"],
        },
        f"8 clients (3 hold + 5 mixed gameplay churn) for 20s: {result['status']}",
    )
    assert result["status"] == "PASS", f"8-player mixed soak failed: {result['failures']}"


@pytest.mark.server
def test_replication_entity_samples_follow_object_registration_and_disconnect(env, run_dir):
    if not env.server_exe or not HEADLESS.is_file():
        pytest.skip("BLOCKED: server and headless builds are required")

    with DedicatedServer(run_dir / "server-entity-samples") as server:
        baseline, baseline_peers = sample_replication_stats(server)
        assert baseline_peers == []
        path = server.run_dir / "client.log"
        with path.open("wb") as log:
            client = subprocess.Popen(
                [str(HEADLESS), "--host", "127.0.0.1", "--port", str(server.port),
                 "--password", server.password, "--mode", "obj-host", "--timeout-ms", "6500"],
                stdout=log, stderr=subprocess.STDOUT,
            )
        try:
            deadline = time.monotonic() + 5
            while "Object Id=0:66002 " not in path.read_text("utf-8", "replace"):
                if client.poll() is not None or time.monotonic() >= deadline:
                    pytest.fail(path.read_text("utf-8", "replace"))
                time.sleep(0.05)

            loaded, loaded_peers = sample_replication_stats(server)
            assert len(loaded_peers) == 1, loaded_peers
            peer = loaded_peers[0]
            assert peer["rtt_ms"] is not None and peer["rtt_ms"] >= 0, peer
            assert peer["tx_bytes_per_s"] >= 0 and peer["rx_bytes_per_s"] >= 0, peer
            assert loaded["players"] == 1, loaded
            assert loaded["actors"] == baseline["actors"] + 1, loaded
            assert loaded["objects"] == baseline["objects"] + 2, loaded
            assert loaded["live"] == baseline["live"] + 3, loaded

            assert client.wait(timeout=10) == 0, path.read_text("utf-8", "replace")
            deadline = time.monotonic() + 5
            after, remaining_peers = sample_replication_stats(server)
            while after["players"] != 0 and time.monotonic() < deadline:
                time.sleep(0.05)
                after, remaining_peers = sample_replication_stats(server)
            assert remaining_peers == []
            for field in ("players", "live", "actors", "objects", "inventories"):
                assert after[field] == baseline[field], (baseline, loaded, after)
            assert after["slots"] >= loaded["live"], (baseline, loaded, after)
        finally:
            if client.poll() is None:
                client.kill()
            client.wait(timeout=5)


@pytest.mark.server
def test_hold_client_stays_connected_while_last_churn_worker_drains(env, run_dir, monkeypatch):
    if not env.server_exe or not HEADLESS.is_file():
        pytest.skip("BLOCKED: server and headless builds are required")

    def slow_cycle(*_):
        time.sleep(7.0)
        return True, 0, ""

    monkeypatch.setattr(server_soak, "_run_client_cycle", slow_cycle)
    result = run_soak(
        clients=2,
        hold_clients=1,
        duration=1.0,
        client_timeout_ms=10000,
        pause_ms=0,
        run_dir=run_dir / "soak-hold-worker-drain",
    )
    assert result["resources"]["actual_duration_s"] >= 7
    assert result["cycles"]["ok"] == 1
    assert result["hold_clients"]["details"] == [
        {"returncode": 0, "shutdown_grace_ms": 500, "forced_exit": False},
    ]
    assert result["status"] == "PASS", result["failures"]
