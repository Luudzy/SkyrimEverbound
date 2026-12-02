"""Exercise the production global-chat fanout through dedicated server and real transport clients."""

from pathlib import Path
import subprocess
import time

import pytest

from lab.server import DedicatedServer


CLIENT = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"
PROBE_PREFIX = "[client] BroadcastProbe "
EXPECTED = [
    "HeadlessProbe " + "A" * 768,
    "HeadlessProbe gap",
    "HeadlessProbe " + "B" * 768,
]


def wait_for_clients(clients, condition, description):
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        outputs = [path.read_text("utf-8", "replace") for _, path in clients]
        if any(proc.poll() is not None for proc, _ in clients):
            pytest.fail(f"client exited before {description}: {[out[-700:] for out in outputs]}")
        if all(condition(out) for out in outputs):
            return
        time.sleep(0.05)
    pytest.fail(f"timed out waiting for {description}: {[out[-700:] for out in outputs]}")


@pytest.mark.server
@pytest.mark.parametrize("player_count", [2, 8])
def test_global_chat_broadcast_preserves_payload_for_each_recipient(env, run_dir, player_count):
    if not env.server_exe or not CLIENT.is_file():
        pytest.skip("BLOCKED: requires isolated server and headless builds")

    root = run_dir / f"broadcast-{player_count}"
    server = DedicatedServer(root / "server")
    clients = []

    def launch(mode, index):
        path = root / f"client-{index}.log"
        with path.open("wb") as log:
            proc = subprocess.Popen(
                [
                    str(CLIENT), "--host", "127.0.0.1", "--port", str(server.port),
                    "--password", server.password, "--mode", mode, "--timeout-ms", "45000",
                ],
                stdout=log, stderr=subprocess.STDOUT, cwd=root,
            )
        clients.append((proc, path))

    try:
        server.start()
        for index in range(player_count - 1):
            launch("broadcast-observer", index)
        wait_for_clients(clients, lambda out: "AuthenticationResponse: Type=kAccepted" in out, "authentication")

        # The sender gets a character before sending through OverlayService and receives its own global chat.
        launch("broadcast-sender", player_count - 1)
        wait_for_clients(clients, lambda out: out.count(PROBE_PREFIX) >= len(EXPECTED), "broadcasts")

        # A reliable shutdown broadcast follows the chat. Read all output through that point to catch duplicates.
        assert server.quit_graceful(timeout=12) == 0
        for proc, path in clients:
            status = proc.wait(timeout=15)
            out = path.read_text("utf-8", "replace")
            assert status == 0, out[-2500:]
            assert "failed to parse packet" not in out, out[-2500:]
            assert "ServerShutdownNotice grace_ms=500" in out, out[-2500:]
            messages = [line.removeprefix(PROBE_PREFIX) for line in out.splitlines() if line.startswith(PROBE_PREFIX)]
            assert messages == EXPECTED
    finally:
        for proc, _ in clients:
            if proc.poll() is None:
                proc.kill()
            proc.wait(timeout=10)
        server.stop()
