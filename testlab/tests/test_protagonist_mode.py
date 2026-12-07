"""Protagonist mode (Gameplay:bProtagonistMode): only the party leader can progress quests.

Two headless clients join the same party (auto party join: the first is the leader, the second a guest). Each sends
one quest StageUpdate and listens for the other's. Loopback only, no game. Offline evidence; not verified in game.
"""
import subprocess
import sys
import time
from pathlib import Path

import pytest

from lab.server import DedicatedServer

CLIENT = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"
LEADER_STAGE, GUEST_STAGE = 10, 20


def _run(run_dir, protagonist: bool | None):
    gameplay = {"bAutoPartyJoin": "true"}
    if protagonist is not None:
        gameplay["bProtagonistMode"] = str(protagonist).lower()
    srv = DedicatedServer(run_dir / "server-protagonist",
                          extra={"General": {"sLogLevel": "info"}, "Gameplay": gameplay})
    try:
        srv.start()

        def spawn(stage):
            return subprocess.Popen([str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
                                     "--mode", "quest-sync", "--claim-id", str(stage), "--timeout-ms", "9000"],
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

        leader = spawn(LEADER_STAGE)
        time.sleep(1.0)  # the leader authenticates first and creates the party
        guest = spawn(GUEST_STAGE)
        leader_out, _ = leader.communicate(timeout=40)
        guest_out, _ = guest.communicate(timeout=40)
        srv.quit_graceful()
        log = srv.log_text()
    finally:
        srv.stop()
    return leader_out, guest_out, log


@pytest.mark.server
@pytest.mark.parametrize("startup_setting", [None, True, False], ids=["default", "enabled", "legacy-disabled"])
def test_protagonist_mode_ignores_guest_but_keeps_leader(run_dir, startup_setting):
    if not CLIENT.exists():
        pytest.skip("BLOCKED: headless client not built")
    leader_out, guest_out, log = _run(run_dir, protagonist=startup_setting)
    assert "ProtagonistMode=1" in leader_out
    assert "ProtagonistMode=1" in guest_out
    assert f"QuestUpdateReceived stage={GUEST_STAGE}" not in leader_out, "guest progressed the quest for the leader"
    assert f"QuestUpdateReceived stage={LEADER_STAGE}" in guest_out, "the leader's update must still reach the guest"
    assert "Protagonist mode: ignored quest update from guest" in log
    if startup_setting is False:
        assert "Protagonist mode is required; ignoring the disabled startup setting." in log


@pytest.mark.server
def test_connected_client_cannot_disable_protagonist_mode(run_dir):
    client = CLIENT
    if not client.exists():
        pytest.skip("Build with xmake build -P testlab/headless -y everbound_headless from the repo root")
    helper = Path(__file__).resolve().parents[1] / "lab/console_quit.py"
    output = run_dir / "connected-client.log"
    with DedicatedServer(run_dir / "server-mode-toggle") as server, output.open("w") as sink:
        proc = subprocess.Popen([str(client), "--host", "127.0.0.1", "--port", str(server.port),
                                 "--password", server.password, "--mode", "idle", "--timeout-ms", "30000"],
                                stdout=sink, stderr=subprocess.STDOUT)
        try:
            def wait_for(marker):
                deadline = time.monotonic() + 8
                while time.monotonic() < deadline:
                    if marker in output.read_text(errors="replace"):
                        return
                    if proc.poll() is not None:
                        break
                    time.sleep(0.05)
                pytest.fail(f"Missing {marker!r} in {output}")

            wait_for("ProtagonistMode=1")
            for command in ("/set Gameplay:bProtagonistMode false", "/SetDifficulty 3"):
                subprocess.run([sys.executable, str(helper), str(server.proc.pid), command], check=True, timeout=5)
            wait_for("SettingsChanged ProtagonistMode=1")
            assert "SettingsChanged ProtagonistMode=0" not in output.read_text(errors="replace")
        finally:
            if proc.poll() is None:
                proc.terminate()
            proc.wait(timeout=5)
