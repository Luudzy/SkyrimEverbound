"""ADR-0012 phase (a): the server logs the protocol version a client announces. Headless client, loopback, no game."""
import re
import subprocess
from pathlib import Path

import pytest

from lab.server import DedicatedServer

CLIENT = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"


@pytest.mark.server
def test_server_logs_client_protocol_version(run_dir):
    if not CLIENT.exists():
        pytest.skip("BLOCKED: headless client not built (xmake -P testlab/headless)")
    srv = DedicatedServer(run_dir / "server-protocol", extra={"General": {"sLogLevel": "info"}})
    try:
        srv.start()
        out = subprocess.run([str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
                              "--mode", "valid", "--timeout-ms", "4000"], capture_output=True, text=True, timeout=30)
        assert "kAccepted" in out.stdout
        srv.quit_graceful()  # flushes the server log
        log = srv.log_text()
    finally:
        srv.stop()
    assert re.search(r"protocol 7 capabilities 0x7f negotiated 0x7f", log), "server must log the announced protocol version"


@pytest.mark.server
def test_server_announces_shutdown_to_capable_clients(run_dir):
    """Two authenticated clients receive the notice and the dedicated process exits cleanly."""
    import time

    if not CLIENT.exists():
        pytest.skip("BLOCKED: headless client not built (xmake -P testlab/headless)")
    srv = DedicatedServer(run_dir / "server-shutdown", extra={"General": {"sLogLevel": "info"}})
    clients = []
    try:
        srv.start()
        for _ in range(2):
            clients.append(subprocess.Popen(
                [str(CLIENT), "--host", "127.0.0.1", "--port", str(srv.port), "--password", srv.password,
                 "--mode", "wait", "--timeout-ms", "20000"],
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            ))
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if len(re.findall(r"New player '.*' \[[0-9a-f]+\] connected with \d+ mods", srv.log_text())) == 2:
                break
            if any(client.poll() is not None for client in clients):
                pytest.fail("A headless client exited before both sessions authenticated")
            time.sleep(0.05)
        else:
            pytest.fail("Both headless sessions did not authenticate before shutdown")

        assert srv.quit_graceful(timeout=12) == 0
        for client in clients:
            out, _ = client.communicate(timeout=30)
            assert "kAccepted" in out
            assert "ServerShutdownNotice grace_ms=500" in out, out[-600:]
        assert "Shutdown notice admitted for 2 client(s)" in srv.log_text()
    finally:
        for client in clients:
            if client.poll() is None:
                client.kill()
            client.communicate()
        srv.stop()
