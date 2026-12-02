"""Out-of-order and duplicate snapshots must not rewind the server's spawn position."""
import re
import subprocess
import time
from pathlib import Path

import pytest

from lab.server import DedicatedServer

HEADLESS = Path(__file__).resolve().parents[1] / "headless/build/windows/x64/releasedbg/everbound_headless.exe"


@pytest.mark.server
@pytest.mark.parametrize("mode", ["movement-order", "legacy-movement-order"])
def test_movement_order_preserves_canonical_position(run_dir, report, mode):
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    server = DedicatedServer(run_dir / "server-movement")
    server.password = ""
    server.start()
    try:
        result = subprocess.run(
            [str(HEADLESS), "--host", "127.0.0.1", "--port", str(server.port),
             "--mode", mode, "--timeout-ms", "6000", "--password", ""],
            capture_output=True, text=True, timeout=20,
        )
        observed = re.findall(r"MOVEMENT_ORDER: CanonicalX=([\d.]+)", result.stdout)
        passed = result.returncode == 0 and observed == ["102", "102"]
        report.add(f"MOVE-ORDER-canonical-{mode}", "PASS" if passed else "FAIL",
                   {"position_x": observed}, "Ticks 100, 102, 101, then a conflicting duplicate 102")
        assert passed, result.stdout + result.stderr
    finally:
        server.stop()


@pytest.mark.server
def test_movement_epoch_fences_an_a_to_b_to_a_handoff(run_dir, report):
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    server = DedicatedServer(run_dir / "server-movement-handoff")
    server.password = ""
    server.start()
    clients = []
    a_log = run_dir / "movement-handoff-a.log"
    b_log = run_dir / "movement-handoff-b.log"

    def start(mode, log):
        with log.open("w", encoding="utf-8") as stream:
            client = subprocess.Popen(
                [str(HEADLESS), "--host", "127.0.0.1", "--port", str(server.port),
                 "--mode", mode, "--timeout-ms", "8000", "--password", ""],
                stdout=stream, stderr=subprocess.STDOUT,
            )
        clients.append(client)
        return client

    try:
        a = start("movement-handoff-a", a_log)
        deadline = time.monotonic() + 5
        while "MOVEMENT_HANDOFF: Epoch=1 CanonicalX=100" not in a_log.read_text(encoding="utf-8"):
            if a.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(a_log.read_text(encoding="utf-8"))
            time.sleep(0.025)

        b = start("movement-handoff-b", b_log)
        assert a.wait(timeout=10) == 0
        a_output = a_log.read_text(encoding="utf-8")
        b_output = b_log.read_text(encoding="utf-8")
        deadline = time.monotonic() + 3
        expected_relays = [f"MOVEMENT_RELAY: Tick={tick} Epoch=3 X={tick} " for tick in (1, 2)]
        while not all(marker in b_output for marker in expected_relays):
            if b.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(a_output + b_output)
            time.sleep(0.025)
            b_output = b_log.read_text(encoding="utf-8")

        observed = re.findall(r"MOVEMENT_HANDOFF: Epoch=(\d+) CanonicalX=([\d.]+)", a_output)
        actor_ids = set(re.findall(r"AssignCharacterResponse: Cookie=70[1-8] ServerId=(\d+)", a_output))
        actor_id = next(iter(actor_ids), None)
        relay_pattern = r"MOVEMENT_RELAY: Tick=(\d+) Epoch=(\d+) X=([\d.]+) ServerId=(\d+)"
        relay_to_a = re.findall(relay_pattern, a_output)
        relay_to_b = re.findall(relay_pattern, b_output)
        passed = (
            observed == [("1", "100"), ("3", "10"), ("3", "1"), ("3", "1"), ("3", "2")]
            and len(actor_ids) == 1
            and relay_to_a == [("10", "2", "10", actor_id)]
            and set(relay_to_b) == {(tick, "3", tick, actor_id) for tick in ("1", "2")}
            and len(relay_to_b) == 2
        )
        report.add("MOVE-EPOCH-A-B-A", "PASS" if passed else "FAIL",
                   {"canonical": observed, "relay_to_a": relay_to_a, "relay_to_b": relay_to_b},
                   "A to B to A with lower capture ticks, delayed epochs and a future epoch")
        assert passed, a_output + b_output
    finally:
        for client in clients:
            if client.poll() is None:
                client.kill()
            client.wait(timeout=5)
        server.stop()


@pytest.mark.server
@pytest.mark.parametrize("destination, expected_x", [("interior", "102"), ("exterior", "102"), ("ext-teleport", "82022"), ("worldspace", "102")])
def test_player_movement_does_not_return_to_a_previous_cell_context(run_dir, report, destination, expected_x):
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    server = DedicatedServer(run_dir / f"server-movement-cell-{destination}")
    server.password = ""
    server.start()
    owner_log = run_dir / "movement-cell-owner.log"
    owner = None

    def args(mode, timeout):
        return [str(HEADLESS), "--host", "127.0.0.1", "--port", str(server.port),
                "--mode", f"{mode}-{destination}", "--timeout-ms", str(timeout), "--password", ""]

    try:
        with owner_log.open("w", encoding="utf-8") as stream:
            owner = subprocess.Popen(args("movement-cell-owner", 10000), stdout=stream, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 5
        while "Cookie=731 " not in owner_log.read_text(encoding="utf-8"):
            if owner.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(owner_log.read_text(encoding="utf-8"))
            time.sleep(0.025)

        observer = subprocess.run(args("movement-cell-observer", 3000), capture_output=True, text=True, timeout=12)
        ticks = re.findall(r"MOVEMENT_RELAY: Tick=(\d+)", observer.stdout)
        new_cell_snapshot = f"MOVEMENT_CELL: Cell=9650 X={expected_x}" in observer.stdout
        passed = observer.returncode == 0 and ticks == ["100"] and new_cell_snapshot
        report.add(f"MOVE-CELL-interior-to-{destination}", "PASS" if passed else "FAIL", {"old_cell_relay_ticks": ticks, "new_cell_snapshot": new_cell_snapshot},
                   "A higher capture tick from the previous interior must not return the player there")
        assert passed, owner_log.read_text(encoding="utf-8") + observer.stdout + observer.stderr
    finally:
        if owner is not None and owner.poll() is None:
            owner.kill()
            owner.wait(timeout=5)
        server.stop()


@pytest.mark.server
def test_teleport_command_returns_consistent_cell_and_position_pair(run_dir, report):
    assert HEADLESS.is_file(), "Build the matching TestLab headless client"
    server = DedicatedServer(run_dir / "server-movement-tp")
    server.password = ""
    server.start()
    owner_log = run_dir / "movement-cell-owner-tp.log"
    owner = None

    def args(mode, timeout):
        return [str(HEADLESS), "--host", "127.0.0.1", "--port", str(server.port),
                "--mode", f"{mode}-tp", "--timeout-ms", str(timeout), "--password", ""]

    try:
        with owner_log.open("w", encoding="utf-8") as stream:
            owner = subprocess.Popen(args("movement-cell-owner", 10000), stdout=stream, stderr=subprocess.STDOUT)
        deadline = time.monotonic() + 5
        while "Cookie=731 " not in owner_log.read_text(encoding="utf-8"):
            if owner.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(owner_log.read_text(encoding="utf-8"))
            time.sleep(0.025)

        observer = subprocess.run(args("movement-cell-observer", 3500), capture_output=True, text=True, timeout=12)
        tp_results = re.findall(r"TP_RESULT: Cell=([0-9a-fA-F]+) X=([\d.]+)", observer.stdout)
        passed = observer.returncode == 0 and tp_results == [("9644", "100"), ("9650", "250")]
        report.add("MOVE-TP-consistent-cell-pos", "PASS" if passed else "FAIL", {"tp_results": tp_results},
                   "TeleportCommandResponse pairs each position with the cell it was actually sampled in")
        assert passed, owner_log.read_text(encoding="utf-8") + observer.stdout + observer.stderr
    finally:
        if owner is not None and owner.poll() is None:
            owner.kill()
            owner.wait(timeout=5)
        server.stop()
