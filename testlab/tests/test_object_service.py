"""ObjectService authorization, cell scoping, lock/activation consistency, and container persistence tests."""
import re
import subprocess
import time
from pathlib import Path

import pytest

from lab.server import DedicatedServer

HEADLESS = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"


def _run(port: int, mode: str, timeout_ms: int = 3000) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(HEADLESS), "--host", "127.0.0.1", "--port", str(port), "--mode", mode, "--timeout-ms", str(timeout_ms), "--password", ""],
        capture_output=True, text=True, timeout=25,
    )


@pytest.mark.server
def test_object_service_enforces_cell_scope_lock_and_activator_ownership(run_dir, report):
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    srv = DedicatedServer(run_dir / "server-object-auth", extra={"General": {"sLogLevel": "debug"}})
    srv.password = ""
    srv.start()
    host_log = run_dir / "obj-host.log"
    with host_log.open("w", encoding="utf-8") as stream:
        host = subprocess.Popen(
            [str(HEADLESS), "--host", "127.0.0.1", "--port", str(srv.port), "--mode", "obj-host", "--timeout-ms", "12000", "--password", ""],
            stdout=stream, stderr=subprocess.STDOUT,
        )
    try:
        # Wait for host to register locked door 0x66001 and container 0x66002 in cell 0x9644.
        deadline = time.monotonic() + 5.0
        while "Object Id=0:66002 " not in host_log.read_text(encoding="utf-8"):
            if host.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(host_log.read_text(encoding="utf-8"))
            time.sleep(0.05)

        # 1) Intruder in foreign cell 0x9645 attempts foreign assign, unlock, activate, and script animation.
        intruder = _run(srv.port, "obj-intruder", timeout_ms=1200)
        assert intruder.returncode == 0, intruder.stdout + intruder.stderr
        time.sleep(0.25)
        host_after_intruder = host_log.read_text(encoding="utf-8")
        assert "AssignObjectsResponse" not in intruder.stdout, intruder.stdout
        assert "OBJ_ANIM:" not in intruder.stdout, "ScriptAnimation must not echo back to sender"
        assert "OBJ_LOCK:" not in host_after_intruder, host_after_intruder
        assert "OBJ_ACTIVATE:" not in host_after_intruder, host_after_intruder
        assert "OBJ_ANIM:" not in host_after_intruder, host_after_intruder

        # 2) Guest in same cell 0x9644 observes canonical lock & container gold=10, fails locked & spoofed activate,
        # then unlocks door, activates with own character, and plays script animation.
        guest = _run(srv.port, "obj-guest", timeout_ms=1500)
        assert guest.returncode == 0, guest.stdout + guest.stderr
        time.sleep(0.3)

        host.terminate()
        host.wait(timeout=5)
        host_out = host_log.read_text(encoding="utf-8")

        guest_player = re.search(r"OBJ_PLAYER: ServerId=(\d+)", guest.stdout)
        assert guest_player, guest.stdout
        guest_sid = guest_player.group(1)

        # Guest received canonical door (First=0, Locked=1, Level=50) and container (First=0, Gold=10, not guest's 99).
        assert "Object Id=0:66001 " in guest.stdout and "First=0 Locked=1 Level=50" in guest.stdout, guest.stdout
        assert "Object Id=0:66002 " in guest.stdout and "First=0 Locked=0 Level=0 Gold=10" in guest.stdout, guest.stdout
        assert "OBJ_ANIM:" not in guest.stdout, "ScriptAnimation must not echo back to sender"

        # Host observed exactly one unlock, exactly one valid activation (by guest_sid, not locked/spoofed), and one anim.
        locks = re.findall(r"OBJ_LOCK: Base=([0-9a-fA-F]+) Locked=(\d+) Level=(\d+)", host_out)
        acts = re.findall(r"OBJ_ACTIVATE: Base=([0-9a-fA-F]+) Activator=(\d+)", host_out)
        anims = re.findall(r"OBJ_ANIM: FormId=([0-9a-fA-F]+) Event=(\S+)", host_out)

        passed = locks == [("66001", "0", "50")] and acts == [("66001", guest_sid)] and anims == [("66001", "doorOpen")]
        report.add(
            "EVB-OBJ-auth-consistency",
            "PASS" if passed else "FAIL",
            {"locks": locks, "activates": acts, "anims": anims, "guest_sid": guest_sid},
            "ObjectService rejects cross-cell assign/lock/activate/anim, locked activation, spoofed activator, and sender echo; relays valid same-cell ops",
        )
        assert passed, host_out + guest.stdout
    finally:
        if host.poll() is None:
            host.kill()
        host.wait(timeout=5)
        srv.stop()
