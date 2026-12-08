"""ADR-0017 headless server integration tests: atomic concurrent withdraw (1->1), door rejection (F1), observer delivery, and cross-session recovery."""
import re
import subprocess
import time
from pathlib import Path

import pytest

from lab.server import DedicatedServer

CLIENT = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"


def _require_headless():
    if not CLIENT.exists():
        pytest.skip("BLOCKED: headless client not built (xmake -P testlab/headless)")


@pytest.mark.server
def test_adr0017_door_cannot_be_credited(run_dir):
    """F1 P1 regression: a Door (IsContainer=false) must be rejected by OnInventoryTransfer."""
    _require_headless()
    srv = DedicatedServer(run_dir / "server-adr0017-door", extra={"General": {"sLogLevel": "info"}})
    try:
        srv.start()
        out = subprocess.run(
            [str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
             "--mode", "inv-transfer-door", "--timeout-ms", "4000"],
            capture_output=True, text=True, timeout=30,
        )
        assert "kAccepted" in out.stdout, out.stdout
        assert "Capabilities=0x7f" in out.stdout, out.stdout
        assert re.search(r"TRANSFER_RESULT:.*Op=100 Result=Rejected AppliedQty=0", out.stdout), out.stdout
    finally:
        srv.stop()


@pytest.mark.server
def test_adr0017_concurrent_withdraw_conserves_single_item_and_notifies_observer(run_dir):
    """Two clients concurrently withdraw the sole item from a shared chest: exactly one Applied (qty=1), one Rejected (qty=0), observer notified."""
    _require_headless()
    srv = DedicatedServer(run_dir / "server-adr0017-race", extra={"General": {"sLogLevel": "info"}})
    try:
        srv.start()
        p1 = subprocess.Popen(
            [str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
             "--mode", "inv-transfer-race", "--timeout-ms", "4000"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )
        p2 = subprocess.Popen(
            [str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
             "--mode", "inv-transfer-race", "--timeout-ms", "4000"],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
        )
        out1, _ = p1.communicate(timeout=30)
        out2, _ = p2.communicate(timeout=30)

        m1 = re.search(r"TRANSFER_RESULT:.*Op=101 Result=(Applied|Rejected) AppliedQty=(\d+)", out1)
        m2 = re.search(r"TRANSFER_RESULT:.*Op=101 Result=(Applied|Rejected) AppliedQty=(\d+)", out2)
        assert m1 and m2, f"Missing results:\nP1:\n{out1}\nP2:\n{out2}"
        results = sorted([(m1.group(1), int(m1.group(2))), (m2.group(1), int(m2.group(2)))])
        assert results == [("Applied", 1), ("Rejected", 0)], f"Expected 1 Applied + 1 Rejected, got {results}\nP1:\n{out1}\nP2:\n{out2}"
        # The loser (or observer) must receive the observation for the winning commit.
        combined = out1 + "\n" + out2
        assert "TRANSFER_OBSERVATION:" in combined, f"Expected observer fanout:\n{combined}"
    finally:
        srv.stop()


@pytest.mark.server
def test_adr0017_cross_session_recovery_replays_archived_outcome(run_dir):
    """A client that disconnects before acknowledging a transfer recovers the immutable Applied outcome on a new connection using its SessionToken."""
    _require_headless()
    srv = DedicatedServer(run_dir / "server-adr0017-recover", extra={"General": {"sLogLevel": "info"}})
    token_file = run_dir / "transfer_token.txt"
    try:
        srv.start()
        # claim-id=99 skips InventoryTransferApplied and disconnects, triggering archive on PlayerLeaveEvent.
        out1 = subprocess.run(
            [str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
             "--mode", "inv-transfer-race", "--claim-id", "99",
             "--profile-release-file", str(token_file), "--timeout-ms", "3000"],
            capture_output=True, text=True, timeout=30,
        )
        assert re.search(r"TRANSFER_RESULT:.*Op=101 Result=Applied AppliedQty=1", out1.stdout), out1.stdout
        assert token_file.exists(), "Token file not written by first session"

        # Small pause so server processes PlayerLeaveEvent.
        time.sleep(0.3)

        # Second session queries archived outcome with valid token -> exact Applied replay without re-mutating.
        out2 = subprocess.run(
            [str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
             "--mode", "inv-transfer-recover", "--profile-release-file", str(token_file), "--timeout-ms", "3000"],
            capture_output=True, text=True, timeout=30,
        )
        assert "TRANSFER_RECOVERY_SENT" in out2.stdout, out2.stdout
        assert re.search(r"TRANSFER_RESULT:.*Op=101 Result=Applied AppliedQty=1", out2.stdout), out2.stdout

        # Tamper secret -> must return RecoveryRequired (never leak archived outcome).
        parts = token_file.read_text(encoding="utf-8").strip().split()
        parts[2] = str(int(parts[2]) ^ 1)
        bad_token_file = run_dir / "transfer_token_bad.txt"
        bad_token_file.write_text(" ".join(parts) + "\n", encoding="utf-8")
        out3 = subprocess.run(
            [str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
             "--mode", "inv-transfer-recover", "--profile-release-file", str(bad_token_file), "--timeout-ms", "3000"],
            capture_output=True, text=True, timeout=30,
        )
        assert re.search(r"TRANSFER_RESULT:.*Op=101 Result=RecoveryRequired AppliedQty=0", out3.stdout), out3.stdout
    finally:
        srv.stop()
