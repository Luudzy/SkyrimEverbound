"""Loopback network fault-injection and stateful storm regressions."""
from pathlib import Path
import re
import subprocess
import time

import pytest

from lab.server import DedicatedServer

HEADLESS = Path(__file__).resolve().parents[1] / "headless" / "build" / "windows" / "x64" / "releasedbg" / "everbound_headless.exe"


def _run_client(port: int, mode: str, timeout_ms: int = 10000) -> subprocess.CompletedProcess:
    return subprocess.run(
        [
            str(HEADLESS),
            "--host", "127.0.0.1",
            "--port", str(port),
            "--mode", mode,
            "--timeout-ms", str(timeout_ms),
            "--password", "",
        ],
        capture_output=True,
        text=True,
        timeout=max(20, timeout_ms // 1000 + 15),
    )


@pytest.mark.server
def test_oversize_object_batch_and_malformed_burst_are_bounded(env, run_dir, report):
    """An oversized AssignObjectsRequest (1200 objects with 1 empty GameId) plus malformed script-anim,
    snapshot, and cross-cell lock packets must clamp cleanly at the 8-bit wire cap (255 -> 254 valid
    objects, never wrapping modulo 256) with zero parse errors."""
    if not env.server_exe:
        pytest.skip("BLOCKED: server not built")
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built")

    srv = DedicatedServer(run_dir / "fault-oversize")
    srv.password = ""
    srv.start()
    try:
        r = _run_client(srv.port, "forge-oversize-obj", timeout_ms=10000)
        time.sleep(0.5)
        alive = srv.proc.poll() is None
        followup = _run_client(srv.port, "valid", timeout_ms=6000) if alive else None
        log = srv.log_text()
    finally:
        srv.stop()

    m = re.search(r"FORGE_OVERSIZE_OBJ: count=(\d+)", r.stdout)
    accepted_count = int(m.group(1)) if m else -1
    parse_errors = log.count("Couldn't parse")
    passed = (
        r.returncode == 0
        and accepted_count == 254
        and alive
        and followup is not None
        and followup.returncode == 0
        and parse_errors == 0
    )
    report.add(
        "fault-oversize-object-batch",
        "PASS" if passed else "FAIL",
        {
            "accepted_count": accepted_count,
            "alive": alive,
            "followup_rc": followup.returncode if followup else None,
            "parse_errors": parse_errors,
        },
        f"1200-object batch + malformed burst bounded to {accepted_count} objects, parse_errors={parse_errors}",
    )
    assert passed, f"stdout={r.stdout}\nstderr={r.stderr}\nlog={log[-2000:]}"


@pytest.mark.server
def test_stateful_duplicate_storm_unordered_movement_and_abrupt_disconnect(env, run_dir, report):
    """20x duplicate NPC deltas + 10x duplicate container deltas + out-of-order/stale-epoch movement +
    abrupt mid-flight disconnect must apply each OperationId exactly once with zero relay amplification."""
    if not env.server_exe:
        pytest.skip("BLOCKED: server not built")
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built")

    obs_log_path = run_dir / "fault-stateful-observer.log"
    srv = DedicatedServer(run_dir / "fault-stateful")
    srv.password = ""
    srv.start()
    try:
        with obs_log_path.open("w", encoding="utf-8") as obs_stream:
            observer = subprocess.Popen(
                [
                    str(HEADLESS),
                    "--host", "127.0.0.1",
                    "--port", str(srv.port),
                    "--mode", "fault-stateful-observer",
                    "--timeout-ms", "15000",
                    "--password", "",
                ],
                stdout=obs_stream,
                stderr=subprocess.STDOUT,
            )
        try:
            deadline = time.monotonic() + 5.0
            while "Type=kAccepted" not in obs_log_path.read_text(encoding="utf-8"):
                if observer.poll() is not None or time.monotonic() >= deadline:
                    pytest.fail(f"observer failed to auth: {obs_log_path.read_text(encoding='utf-8')}")
                time.sleep(0.05)
            time.sleep(0.2)

            storm = _run_client(srv.port, "fault-stateful-storm", timeout_ms=10000)
            time.sleep(0.6)
            verify = _run_client(srv.port, "fault-stateful-verify", timeout_ms=10000)
            time.sleep(0.3)
        finally:
            if observer.poll() is None:
                observer.terminate()
                try:
                    observer.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    observer.kill()
                    observer.wait(timeout=5)

        alive = srv.proc.poll() is None
        log = srv.log_text()
    finally:
        srv.stop()

    obs_text = obs_log_path.read_text(encoding="utf-8")
    relayed_counts = [int(c) for c in re.findall(r"FAULT_OBSERVER_INV: ServerId=\d+ Count=(-?\d+)", obs_text)]
    npc_m = re.search(r"FAULT_VERIFY_NPC: Gold=(-?\d+)", verify.stdout)
    obj_m = re.search(r"FAULT_VERIFY_OBJ: Gold=(-?\d+)", verify.stdout)
    npc_gold = int(npc_m.group(1)) if npc_m else -1
    obj_gold = int(obj_m.group(1)) if obj_m else -1
    parse_errors = log.count("Couldn't parse")

    passed = (
        storm.returncode == 0
        and verify.returncode == 0
        and npc_gold == 90
        and obj_gold == 85
        and relayed_counts.count(-10) == 1
        and relayed_counts.count(-15) == 1
        and alive
        and parse_errors == 0
    )
    report.add(
        "fault-stateful-storm",
        "PASS" if passed else "FAIL",
        {
            "storm_rc": storm.returncode,
            "verify_rc": verify.returncode,
            "npc_gold": npc_gold,
            "obj_gold": obj_gold,
            "observer_relayed_counts": relayed_counts,
            "alive": alive,
            "parse_errors": parse_errors,
        },
        f"20x/10x duplicate storm + unordered movement + disconnect -> npc={npc_gold}, obj={obj_gold}, relays={relayed_counts}",
    )
    assert passed, (
        f"storm={storm.returncode} verify={verify.returncode} npc_gold={npc_gold} obj_gold={obj_gold} "
        f"relays={relayed_counts} parse_errors={parse_errors}\n"
        f"storm_out={storm.stdout}\nverify_out={verify.stdout}\nobs={obs_text}\nlog={log[-2000:]}"
    )
