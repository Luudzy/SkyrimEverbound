"""RequestHealthChangeBroadcast: the sender must be able to see the target and the delta must be bounded.
Evidence for the fix: before it, any connected client could change the health of any actor on the server (round 0.2 protocol audit)."""
import re
import subprocess
import time
from pathlib import Path

import pytest

from lab.server import DedicatedServer

HEADLESS = (Path(__file__).resolve().parents[1] / "headless" / "build" / "windows" / "x64" / "releasedbg" / "everbound_headless.exe")
RESP = re.compile(r"AssignCharacterResponse: Cookie=(\d+) ServerId=(\d+) OwnershipEpoch=(\d+) Owner=(\d)")


def _args(port, mode, timeout_ms):
    return [str(HEADLESS), "--host", "127.0.0.1", "--port", str(port), "--mode", mode, "--timeout-ms", str(timeout_ms), "--password", ""]


@pytest.fixture
def health_server(run_dir):
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built (xmake -P testlab/headless)")
    # _target() holds a QER quest-alias actor; enable auto-party-join so nearby combat exercises range/bounds
    # within the same narrative scope (out-of-scope QER rejection is covered by test_quest_entity_registry.py).
    srv = DedicatedServer(
        run_dir / "server-health",
        extra={"General": {"sLogLevel": "debug"}, "Gameplay": {"bAutoPartyJoin": "true"}},
    )
    srv.password = ""
    srv.start()
    yield srv
    srv.stop()


def _target(port):
    """Holds a client that creates a party and owns an actor; returns the holder process."""
    holder = subprocess.Popen(_args(port, "qer-party-hold:25:ef0:a27cc", 14000), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    time.sleep(2.0)
    return holder


def _server_id(output):
    found = RESP.findall(output)
    assert found, output
    return int(found[0][1])


def _finish(p):
    try:
        out, _ = p.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        p.kill()
        out, _ = p.communicate()
    return out


def _send(port, kind, server_id, delta):
    return subprocess.run(_args(port, f"health-{kind}:{server_id}:{delta}", 8000), capture_output=True, text=True, timeout=40)


@pytest.mark.server
def test_health_change_from_a_sender_that_cannot_see_the_target_is_ignored(health_server, report):
    holder = _target(health_server.port)
    # The server id is only printed when the holder exits, so read the log of the first assignment instead.
    time.sleep(0.5)
    ids = re.findall(r"Entity ([0-9A-Fa-f]+) is canonical", health_server.log_text())
    assert ids, health_server.log_text()[-600:]
    server_id = int(ids[0], 16)

    far = _send(health_server.port, "far", server_id, 25.0)
    time.sleep(1.5)
    log = health_server.log_text()
    _finish(holder)

    ignored = "the sender is out of range of the target" in log
    applied = f"Applying health change of 25 to server id {server_id:x}" in log
    passed = far.returncode == 0 and ignored and not applied
    report.add("HEALTH-out-of-range-ignored", "PASS" if passed else "FAIL", {"ignored": ignored, "applied": applied}, "a player in another worldspace cannot change an actor's health")
    assert passed, (far.stdout[-300:], ignored, applied)


@pytest.mark.server
def test_health_change_from_a_nearby_sender_is_still_applied(health_server, report):
    holder = _target(health_server.port)
    time.sleep(0.5)
    ids = re.findall(r"Entity ([0-9A-Fa-f]+) is canonical", health_server.log_text())
    assert ids
    server_id = int(ids[0], 16)

    near = _send(health_server.port, "near", server_id, -25.0)
    time.sleep(1.5)
    log = health_server.log_text()
    _finish(holder)

    applied = f"Applying health change of -25 to server id {server_id:x}" in log
    passed = near.returncode == 0 and applied
    report.add("HEALTH-nearby-applied", "PASS" if passed else "FAIL", {"applied": applied}, "legitimate combat damage between nearby players keeps working")
    assert passed, (near.stdout[-300:], applied, [l for l in log.splitlines() if "health" in l.lower()][-5:])


@pytest.mark.server
def test_non_qer_health_broadcast_relays_and_persists_for_late_observer(health_server, report):
    """Non-owner combat damage (-25) and healing (+10) on an ordinary persistent NPC must relay to the owner
    and produce canonical health 85 in a late-joining observer's CharacterSpawnRequest."""
    owner = subprocess.Popen(_args(health_server.port, "health-npc-owner", 12000), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    assert owner.stdout is not None
    server_id = None
    owner_prefix_lines = []
    while True:
        line = owner.stdout.readline()
        if not line:
            break
        owner_prefix_lines.append(line)
        m = RESP.search(line)
        if m and m.group(1) == "571":
            server_id = int(m.group(2))
            break
    assert server_id is not None, "".join(owner_prefix_lines)

    dmg = _send(health_server.port, "near", server_id, -25.0)
    heal = _send(health_server.port, "near", server_id, 10.0)
    late = subprocess.run(_args(health_server.port, "health-late-observer", 8000), capture_output=True, text=True, timeout=40)
    owner_out = "".join(owner_prefix_lines) + _finish(owner)

    relays = re.findall(r"HEALTH_RELAY: ServerId=(\d+) Delta=([-\d.]+)", owner_out)
    spawns = re.findall(r"SPAWN_HEALTH: ServerId=(\d+) Present=(\d) Health=([-\d.]+)", late.stdout)
    passed = (
        dmg.returncode == 0
        and heal.returncode == 0
        and late.returncode == 0
        and relays == [(str(server_id), "-25"), (str(server_id), "10")]
        and spawns == [(str(server_id), "1", "85")]
    )
    report.add(
        "HEALTH-non-qer-late-observer",
        "PASS" if passed else "FAIL",
        {"server_id": server_id, "relays": relays, "spawns": spawns},
        "Non-owner damage/heal on non-QER NPC relays to owner and persists for late observer",
    )
    assert passed, (dmg.stdout, heal.stdout, late.stdout, owner_out)


@pytest.mark.server
def test_absurd_health_delta_is_ignored(health_server, report):
    holder = _target(health_server.port)
    time.sleep(0.5)
    ids = re.findall(r"Entity ([0-9A-Fa-f]+) is canonical", health_server.log_text())
    assert ids
    server_id = int(ids[0], 16)

    near = _send(health_server.port, "near", server_id, 5000000.0)
    time.sleep(1.5)
    log = health_server.log_text()
    _finish(holder)

    ignored = "the delta is out of bounds" in log
    passed = near.returncode == 0 and ignored
    report.add("HEALTH-absurd-delta-ignored", "PASS" if passed else "FAIL", {"ignored": ignored}, "an absurd delta is not relayed")
    assert passed, (near.stdout[-300:], ignored)
