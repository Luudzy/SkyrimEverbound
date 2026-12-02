"""Short server soak test (Item 8, 4 clients for 15s with hold + churn and graceful /quit)."""
from pathlib import Path
import sys

import pytest

TESTLAB_ROOT = Path(__file__).resolve().parents[1]
if str(TESTLAB_ROOT) not in sys.path:
    sys.path.insert(0, str(TESTLAB_ROOT))

from scripts.server_soak import HEADLESS, run_soak  # noqa: E402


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
