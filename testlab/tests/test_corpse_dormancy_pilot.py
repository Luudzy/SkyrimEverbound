"""ADR-0015 experimental corpse dormancy server pilot tests.

Verifies:
1. Disabled by default: confirmed dead persistent NPC removed on disconnect does not persist when flag is off.
2. Enabled (`Gameplay:bEnableExperimentalCorpseDormancy = true`): confirmed dead persistent NPC retains
   confirmed death and looted inventory when the last owner departs and a player later returns reporting it alive
   with full pre-loot inventory.
"""
import re
import subprocess
import time
from pathlib import Path

import pytest

from lab.server import DedicatedServer

HEADLESS = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"


def _run(port: int, mode: str, timeout_ms: int = 4000) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(HEADLESS), "--host", "127.0.0.1", "--port", str(port), "--mode", mode, "--timeout-ms", str(timeout_ms), "--password", ""],
        capture_output=True, text=True, timeout=25,
    )


@pytest.mark.server
@pytest.mark.parametrize(
    "enabled, expected",
    [
        pytest.param(False, ("0", "5"), id="disabled-by-default"),
        pytest.param(True, ("1", "2"), id="experimental-enabled"),
    ],
)
def test_corpse_dormancy_pilot_preserves_death_and_loot_only_when_enabled(run_dir, report, enabled, expected):
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    extra = {"General": {"sLogLevel": "debug"}}
    if enabled:
        extra["Gameplay"] = {"bEnableExperimentalCorpseDormancy": "true"}

    srv = DedicatedServer(run_dir / f"server-dormancy-{int(enabled)}", extra=extra)
    srv.password = ""
    srv.start()
    try:
        first = _run(srv.port, "dormancy-kill-loot", timeout_ms=1500)
        assert first.returncode == 0, first.stdout + first.stderr
        time.sleep(0.5)  # allow disconnect cleanup / dormancy park

        second = _run(srv.port, "dormancy-reenter", timeout_ms=4000)
        observed = re.findall(r"DORMANCY_REENTER: Dead=(\d+) Gold=(-?\d+)", second.stdout)
        passed = second.returncode == 0 and observed == [expected]
        report.add(
            f"DORMANCY-pilot-{'on' if enabled else 'off'}",
            "PASS" if passed else "FAIL",
            {"enabled": enabled, "observed": observed, "expected": expected},
            "Persistent dead NPC preserves confirmed death and looted inventory when experimental dormancy is enabled, and stays off by default",
        )
        assert passed, first.stdout + second.stdout + second.stderr
    finally:
        srv.stop()


@pytest.mark.server
def test_corpse_dormancy_pilot_expires_after_configured_lifetime(run_dir, report):
    """Periodic OnUpdate expiration drops dormant records after uCorpseDormancyLifetimeSec elapses."""
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    srv = DedicatedServer(
        run_dir / "server-dormancy-ttl",
        extra={
            "General": {"sLogLevel": "debug"},
            "Gameplay": {
                "bEnableExperimentalCorpseDormancy": "true",
                "uCorpseDormancyLifetimeSec": "1",
            },
        },
    )
    srv.password = ""
    srv.start()
    try:
        first = _run(srv.port, "dormancy-kill-loot", timeout_ms=1500)
        assert first.returncode == 0, first.stdout + first.stderr
        time.sleep(2.2)  # allow disconnect park + 1s TTL expiration + periodic sweep

        second = _run(srv.port, "dormancy-reenter", timeout_ms=4000)
        observed = re.findall(r"DORMANCY_REENTER: Dead=(\d+) Gold=(-?\d+)", second.stdout)
        passed = second.returncode == 0 and observed == [("0", "5")]
        report.add(
            "DORMANCY-pilot-ttl-expire",
            "PASS" if passed else "FAIL",
            {"observed": observed},
            "Dormant corpse record expires after configured uCorpseDormancyLifetimeSec",
        )
        assert passed, first.stdout + second.stdout + second.stderr
    finally:
        srv.stop()


@pytest.mark.server
def test_corpse_dormancy_pilot_preserves_monotonic_loot_across_multiple_reentries(run_dir, report):
    """Repeated departure/re-entry preserves cumulative looting (5 -> 2 -> 1) and never revives or restores loot."""
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    srv = DedicatedServer(
        run_dir / "server-dormancy-multi",
        extra={
            "General": {"sLogLevel": "debug"},
            "Gameplay": {"bEnableExperimentalCorpseDormancy": "true"},
        },
    )
    srv.password = ""
    srv.start()
    try:
        first = _run(srv.port, "dormancy-kill-loot", timeout_ms=1500)
        assert first.returncode == 0, first.stdout + first.stderr
        time.sleep(0.5)

        second = _run(srv.port, "dormancy-reenter-loot", timeout_ms=1500)
        obs2 = re.findall(r"DORMANCY_REENTER: Dead=(\d+) Gold=(-?\d+)", second.stdout)
        assert second.returncode == 0 and obs2 == [("1", "2")], second.stdout + second.stderr
        time.sleep(0.5)

        third = _run(srv.port, "dormancy-reenter", timeout_ms=4000)
        obs3 = re.findall(r"DORMANCY_REENTER: Dead=(\d+) Gold=(-?\d+)", third.stdout)
        passed = third.returncode == 0 and obs3 == [("1", "1")]
        report.add(
            "DORMANCY-pilot-multi-reentry",
            "PASS" if passed else "FAIL",
            {"reentry_1": obs2, "reentry_2": obs3},
            "Multiple dormancy cycles preserve confirmed death and further looting (5 -> 2 -> 1)",
        )
        assert passed, first.stdout + second.stdout + third.stdout + third.stderr
    finally:
        srv.stop()
