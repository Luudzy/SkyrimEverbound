"""Out-of-order and duplicate snapshots must not rewind the server's spawn position."""
import re
import subprocess
from pathlib import Path

import pytest

from lab.server import DedicatedServer

HEADLESS = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"


@pytest.mark.server
def test_movement_order_preserves_canonical_position(run_dir, report):
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    server = DedicatedServer(run_dir / "server-movement")
    server.password = ""
    server.start()
    try:
        result = subprocess.run(
            [str(HEADLESS), "--host", "127.0.0.1", "--port", str(server.port),
             "--mode", "movement-order", "--timeout-ms", "6000", "--password", ""],
            capture_output=True, text=True, timeout=20,
        )
        observed = re.findall(r"MOVEMENT_ORDER: CanonicalX=([\d.]+)", result.stdout)
        passed = result.returncode == 0 and observed == ["102", "102"]
        report.add("MOVE-ORDER-canonical", "PASS" if passed else "FAIL",
                   {"position_x": observed}, "Ticks 100, 102, 101, then a conflicting duplicate 102")
        assert passed, result.stdout + result.stderr
    finally:
        server.stop()
