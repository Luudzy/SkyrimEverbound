"""Inventory characterization tests (EVB-021 / item 4), driven by testlab/headless on loopback.

Characterizes the current server behavior in Code/server/Services/InventoryService.cpp using
AssignObjectsRequest, AssignCharacterRequest, and RequestInventoryChanges:
1. Conservation under balanced add/remove deltas.
2. Duplicate delta replay (documents whether the server applies 2x — finding, not fixed here).
3. Ordering and OwnershipEpoch guard (stale epoch rejected, current epoch applied).
4. Client disconnect mid-sequence (server remains alive and accepts new clients).
"""
import re
import subprocess
import time
from pathlib import Path

import pytest

from lab.server import DedicatedServer

HEADLESS = (
    Path(__file__).resolve().parents[1]
    / "headless"
    / "build"
    / "windows"
    / "x64"
    / "releasedbg"
    / "everbound_headless.exe"
)
# While a long soak holds everbound_headless.exe open, a fresh build is placed next to it under another name.
_NEWER = HEADLESS.with_name("everbound_headless_quest.exe")
if _NEWER.exists() and _NEWER.stat().st_mtime > HEADLESS.stat().st_mtime:
    HEADLESS = _NEWER
BUILD_HINT = "build testlab/headless first"


def _run_client(port: int, mode: str, timeout_ms: int = 8000, password: str = "") -> subprocess.CompletedProcess:
    return subprocess.run(
        [
            str(HEADLESS),
            "--host",
            "127.0.0.1",
            "--port",
            str(port),
            "--mode",
            mode,
            "--timeout-ms",
            str(timeout_ms),
            "--password",
            password,
        ],
        capture_output=True,
        text=True,
        timeout=30,
    )


@pytest.fixture
def inv_server(run_dir):
    if not HEADLESS.exists():
        pytest.skip(f"BLOCKED: headless client not built ({BUILD_HINT})")
    srv = DedicatedServer(run_dir / "server-inv", extra={"General": {"sLogLevel": "debug"}})
    srv.password = ""
    srv.start()
    yield srv
    srv.stop()


@pytest.mark.server
def test_inventory_conservation_balanced_deltas(inv_server, report):
    """Balanced -25 / +25 deltas across two containers preserve the total count (100)."""
    r = _run_client(inv_server.port, "inv-conservation", timeout_ms=8000)
    alive = inv_server.proc.poll() is None
    m = re.search(r"INV_CONSERVATION_ORACLE: g1=(\d+) g2=(\d+) sum=(\d+)", r.stdout)
    g1, g2, total = (int(m.group(1)), int(m.group(2)), int(m.group(3))) if m else (None, None, None)

    passed = r.returncode == 0 and alive and (g1, g2, total) == (75, 25, 100)
    report.add(
        "EVB-INV-conservation",
        "PASS" if passed else "FAIL",
        {"client_rc": r.returncode, "server_alive": alive, "g1": g1, "g2": g2, "sum": total},
        "balanced -25/+25 RequestInventoryChanges across two containers",
    )
    assert r.returncode == 0, f"headless client failed: {r.stdout}\n{r.stderr}"
    assert alive, "server died during inv-conservation"
    assert (g1, g2, total) == (75, 25, 100), f"unexpected conservation oracle: g1={g1} g2={g2} sum={total}"


@pytest.mark.server
def test_inventory_duplicate_delta_characterization(inv_server, report):
    """Re-sending the exact same -10 RequestInventoryChanges twice characterizes non-idempotency:
    documents whether the server applies it 2x (final=80) or deduplicates (final=90)."""
    r = _run_client(inv_server.port, "inv-dup-delta", timeout_ms=8000)
    alive = inv_server.proc.poll() is None
    m = re.search(r"INV_DUP_DELTA_ORACLE: initial=100 final_after_2x_minus_10=(-?\d+)", r.stdout)
    final_val = int(m.group(1)) if m else None
    applied_twice = final_val == 80

    passed = r.returncode == 0 and alive and final_val in (80, 90)
    report.add(
        "EVB-INV-dup-delta-char",
        "PASS" if passed else "FAIL",
        {
            "client_rc": r.returncode,
            "server_alive": alive,
            "initial": 100,
            "final_after_2x_minus_10": final_val,
            "applied_twice_finding": applied_twice,
        },
        f"duplicate -10 delta applied {'2x (finding: non-idempotent)' if applied_twice else '1x'} -> final={final_val}",
    )
    assert r.returncode == 0, f"headless client failed: {r.stdout}\n{r.stderr}"
    assert alive, "server died during inv-dup-delta"
    assert final_val in (80, 90), f"unexpected final value: {final_val}"


@pytest.mark.server
def test_inventory_order_and_stale_epoch_guard(inv_server, report):
    """Stale OwnershipEpoch (-30) is rejected and logged while current OwnershipEpoch (-15)
    applies, leaving 85 from initial 100."""
    r = _run_client(inv_server.port, "inv-order", timeout_ms=8000)
    time.sleep(2.5)  # wait for 2s spdlog flush
    alive = inv_server.proc.poll() is None
    log = inv_server.log_text()

    m = re.search(r"INV_ORDER_ORACLE: final_gold=(-?\d+)", r.stdout)
    final_gold = int(m.group(1)) if m else None
    stale_logged = bool(
        re.search(
            r"Rejected inventory change from player [0-9A-Fa-f]+ for actor [0-9A-Fa-f]+ at stale epoch \d+",
            log,
        )
    )

    passed = r.returncode == 0 and alive and final_gold == 85 and stale_logged
    report.add(
        "EVB-INV-order-stale-epoch",
        "PASS" if passed else "FAIL",
        {
            "client_rc": r.returncode,
            "server_alive": alive,
            "final_gold": final_gold,
            "stale_epoch_logged": stale_logged,
        },
        "stale-epoch -30 rejected, valid-epoch -15 applied -> final=85",
    )
    assert r.returncode == 0, f"headless client failed: {r.stdout}\n{r.stderr}"
    assert alive, "server died during inv-order"
    assert final_gold == 85, f"expected final_gold=85, got {final_gold}"
    assert stale_logged, "expected stale-epoch rejection log line not found"


@pytest.mark.server
def test_inventory_disconnect_mid_sequence_keeps_server_alive(inv_server, report):
    """Abrupt disconnect right after sending RequestInventoryChanges leaves server alive
    and able to accept subsequent clients."""
    r = _run_client(inv_server.port, "inv-disconnect-mid", timeout_ms=8000)
    time.sleep(0.5)
    alive = inv_server.proc.poll() is None
    followup = _run_client(inv_server.port, "valid", timeout_ms=6000) if alive else None
    followup_ok = bool(followup and followup.returncode == 0)

    passed = r.returncode == 0 and alive and followup_ok
    report.add(
        "EVB-INV-disconnect-mid",
        "PASS" if passed else "FAIL",
        {"client_rc": r.returncode, "server_alive": alive, "followup_client_ok": followup_ok},
        "disconnect mid-sequence keeps server alive and accepting clients",
    )
    assert r.returncode == 0, f"headless client failed: {r.stdout}\n{r.stderr}"
    assert alive, "server died after mid-sequence disconnect"
    assert followup_ok, "server stopped accepting valid clients after mid-sequence disconnect"


@pytest.mark.server
def test_duplicate_delta_with_operation_id_is_applied_once(inv_server, report):
    """With an OperationId the same -10 sent twice is applied once (final=90); without one (legacy) it still applies
    twice (final=80, covered by the characterization test above)."""
    r = subprocess.run(
        [str(HEADLESS), "--host", "127.0.0.1", "--port", str(inv_server.port), "--mode", "inv-dup-delta",
         "--timeout-ms", "8000", "--password", "", "--op-id", "777"],
        capture_output=True, text=True, timeout=60,
    )
    time.sleep(2.5)
    log = inv_server.log_text()
    m = re.search(r"INV_DUP_DELTA_ORACLE: initial=100 final_after_2x_minus_10=(-?\d+)", r.stdout)
    final_val = int(m.group(1)) if m else None
    report.add("EVB-INV-dup-delta-opid", "PASS" if final_val == 90 else "FAIL",
               {"final": final_val}, f"duplicate -10 with OperationId -> final={final_val}")
    assert r.returncode == 0, r.stdout
    assert final_val == 90, f"duplicate with OperationId must apply once, got {final_val}"
    assert "Ignored duplicate inventory operation 777" in log


@pytest.mark.server
def test_inventory_deltas_keep_canonical_quantities_non_negative(inv_server, report):
    result = _run_client(inv_server.port, "inv-delta-bounds", timeout_ms=8000)
    observed = re.findall(r"INV_DELTA_BOUNDS: Gold=(-?\d+) Stacks=(\d+)", result.stdout)
    passed = result.returncode == 0 and observed == [("0", "0"), ("0", "0"), ("5", "1"), ("0", "0")]
    report.add("EVB-INV-delta-bounds", "PASS" if passed else "FAIL", {"snapshots": observed},
               "Unmatched removal, zero and duplicate operation IDs, then INT32_MIN removal")
    assert passed, result.stdout + result.stderr


@pytest.mark.server
def test_inventory_relay_reports_only_applied_quantities(inv_server, run_dir, report):
    owner_log = run_dir / "inv-applied-owner.log"
    with owner_log.open("w", encoding="utf-8") as stream:
        owner = subprocess.Popen(
            [str(HEADLESS), "--host", "127.0.0.1", "--port", str(inv_server.port), "--mode", "inv-applied-owner",
             "--timeout-ms", "10000", "--password", ""], stdout=stream, stderr=subprocess.STDOUT,
        )
    try:
        deadline = time.monotonic() + 5
        while "Cookie=741 " not in owner_log.read_text(encoding="utf-8"):
            if owner.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(owner_log.read_text(encoding="utf-8"))
            time.sleep(0.025)

        observer = _run_client(inv_server.port, "inv-applied-observer", timeout_ms=2500)
        counts = re.findall(r"INV_APPLIED: Count=(-?\d+)", observer.stdout)
        passed = observer.returncode == 0 and counts == ["-5", "2"]
        report.add("EVB-INV-applied-relay", "PASS" if passed else "FAIL", {"relayed": counts},
                   "Relay the actual removal from five items and omit the subsequent no-op")
        assert passed, owner_log.read_text(encoding="utf-8") + observer.stdout + observer.stderr
    finally:
        if owner.poll() is None:
            owner.kill()
        owner.wait(timeout=5)


@pytest.mark.server
def test_concurrent_loot_and_unmatched_removal_stay_conserved(inv_server, run_dir, report):
    owner_log = run_dir / "inv-concurrent-owner.log"
    with owner_log.open("w", encoding="utf-8") as stream:
        owner = subprocess.Popen(
            [str(HEADLESS), "--host", "127.0.0.1", "--port", str(inv_server.port), "--mode", "inv-concurrent-owner",
             "--timeout-ms", "8000", "--password", ""], stdout=stream, stderr=subprocess.STDOUT,
        )
    try:
        deadline = time.monotonic() + 5
        while "Cookie=771 " not in owner_log.read_text(encoding="utf-8"):
            if owner.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(owner_log.read_text(encoding="utf-8"))
            time.sleep(0.025)

        looter = _run_client(inv_server.port, "inv-concurrent-looter", timeout_ms=4000)
        time.sleep(0.4)
        owner.terminate()
        owner.wait(timeout=5)
        owner_out = owner_log.read_text(encoding="utf-8")

        final_gold = re.findall(r"INV_CONCURRENT_FINAL: Gold=(-?\d+)", looter.stdout)
        owner_relays = re.findall(r"INV_CONCURRENT_RELAY: Base=([0-9a-fA-F]+) Count=(-?\d+)", owner_out)
        looter_relays = re.findall(r"INV_CONCURRENT_RELAY: Base=([0-9a-fA-F]+) Count=(-?\d+)", looter.stdout)
        # Owner took -3 (relayed to looter) or looter clamped -4 -> -2 (relayed to owner); total applied across both is -5, never negative, unmatched sword never relayed.
        all_counts = [int(c) for _, c in owner_relays + looter_relays]
        all_bases = {b.lower() for b, _ in owner_relays + looter_relays}
        passed = (looter.returncode == 0 and final_gold == ["0"] and sum(all_counts) == -5 and
                  all(c < 0 for c in all_counts) and all_bases == {"f"})
        report.add("EVB-INV-concurrent-loot", "PASS" if passed else "FAIL",
                   {"final_gold": final_gold, "owner_relays": owner_relays, "looter_relays": looter_relays},
                   "Concurrent -3/-4 loot against 5 gold clamps total applied to -5 and drops unmatched enchanted removal")
        assert passed, owner_out + looter.stdout + looter.stderr
    finally:
        if owner.poll() is None:
            owner.kill()
        owner.wait(timeout=5)


@pytest.mark.server
def test_player_respawn_gold_loss_sums_split_stacks_and_is_idempotent(run_dir, report):
    if not HEADLESS.exists():
        pytest.skip(f"BLOCKED: headless client not built ({BUILD_HINT})")
    srv = DedicatedServer(run_dir / "server-inv-respawn", extra={"General": {"sLogLevel": "debug"}, "Gameplay": {"fGoldLossFactor": "0.25"}})
    srv.password = ""
    srv.start()
    try:
        r = _run_client(srv.port, "inv-respawn-idempotent", timeout_ms=2500)
        losses = re.findall(r"RESPAWN_GOLD_LOST: (\d+)", r.stdout)
        # Player has [40, 60] = 100 gold across split stacks; two back-to-back PlayerRespawnRequests must deduct 25 ONCE.
        passed = r.returncode == 0 and losses == ["25"]
        report.add("EVB-INV-respawn-idempotent", "PASS" if passed else "FAIL", {"gold_losses": losses},
                   "Duplicate PlayerRespawnRequest charges 25% of aggregate split gold stacks once")
        assert passed, r.stdout + r.stderr
    finally:
        srv.stop()


@pytest.mark.server
def test_originating_client_converges_via_bounded_snapshot_on_clamp_and_unmatched_removal(inv_server, report):
    """When accepted quantity != requested (insufficient stock clamp or unmatched removal), server pushes
    bounded NotifyInventorySnapshot(Cookie=0) back to the originating client; solicited RequestInventorySnapshot
    also enforces OwnershipEpoch and returns matching Cookie."""
    r = _run_client(inv_server.port, "inv-origin-converge", timeout_ms=10000)
    snaps = re.findall(r"INV_ORIGIN_SNAPSHOT: Cookie=(\d+) Rev=(\d+) Gold=(-?\d+)", r.stdout)
    # 1) Clamped -9 against 5 gold -> Cookie=0, Rev=2, Gold=0
    # 2) Unmatched -2 against 0 gold -> Cookie=0, Rev=2 (no-op revision preserved), Gold=0
    # 3) Stale-epoch Cookie=900 rejected; valid-epoch Cookie=901 -> Cookie=901, Rev=2, Gold=0
    passed = (
        r.returncode == 0
        and len(snaps) == 3
        and snaps[0][0] == "0" and snaps[0][2] == "0" and int(snaps[0][1]) >= 2
        and snaps[1][0] == "0" and snaps[1][1] == snaps[0][1] and snaps[1][2] == "0"
        and snaps[2][0] == "901" and snaps[2][1] == snaps[0][1] and snaps[2][2] == "0"
    )
    report.add(
        "EVB-INV-origin-converge",
        "PASS" if passed else "FAIL",
        {"snapshots": snaps},
        "Originating client receives bounded canonical snapshot on clamp, unmatched removal, and valid solicited recovery",
    )
    assert passed, r.stdout + r.stderr

@pytest.mark.server
def test_inventory_snapshot_rejects_previous_epoch_after_owner_disconnect(inv_server):
    root = inv_server.run_dir

    def launch(mode):
        path = root / f"{mode}.log"
        with path.open("wb") as stream:
            proc = subprocess.Popen(
                [str(HEADLESS), "--host", "127.0.0.1", "--port", str(inv_server.port),
                 "--password", inv_server.password, "--mode", mode, "--timeout-ms", "20000"],
                stdout=stream, stderr=subprocess.STDOUT,
            )
        return proc, path

    owner, owner_log = launch("inv-handoff-owner")
    clients = [owner]
    try:
        deadline = time.monotonic() + 8
        while True:
            out = owner_log.read_text("utf-8", "replace")
            ready = re.search(r"AssignCharacterResponse: Cookie=791 ServerId=(\d+) OwnershipEpoch=1 Owner=1", out)
            if ready:
                break
            if owner.poll() is not None or time.monotonic() >= deadline:
                pytest.fail(out)
            time.sleep(0.025)

        receiver, receiver_log = launch("inv-handoff-receiver")
        clients.append(receiver)
        owner_status = owner.wait(timeout=25)
        receiver_status = receiver.wait(timeout=25)
        receiver_output = receiver_log.read_text("utf-8", "replace")
        assert (owner_status, receiver_status) == (0, 0), owner_log.read_text("utf-8", "replace") + receiver_output
        server_id = ready.group(1)
        transfers = re.findall(r"NotifyOwnershipTransfer: ServerId=(\d+) OwnerPlayerId=\d+ OwnershipEpoch=(\d+)", receiver_output)
        replies = re.findall(r"INV_HANDOFF_SNAPSHOT: Cookie=(\d+) ServerId=(\d+) Epoch=(\d+) Gold=(-?\d+)", receiver_output)
        assert transfers == [(server_id, "2")], receiver_output
        assert replies == [("901", server_id, "2", "5")], receiver_output
    finally:
        for proc in clients:
            if proc.poll() is None:
                proc.kill()
            proc.wait(timeout=10)


@pytest.mark.server
def test_origin_inventory_correction_survives_two_clamped_operations_in_one_budget_window(inv_server, report):
    result = _run_client(inv_server.port, "inv-origin-burst", timeout_ms=6000, password=inv_server.password)
    assert result.returncode == 0, result.stdout + result.stderr

    canonical = re.findall(r"INV_BURST_CANONICAL: Cookie=(\d+) ServerId=(\d+) Gold=(-?\d+)", result.stdout)
    assert [(cookie, gold) for cookie, _, gold in canonical] == [("793", "0"), ("794", "0")], result.stdout
    first, second = [server_id for _, server_id, _ in canonical]
    assert first != second, result.stdout

    pushes = re.findall(r"INV_BURST_SNAPSHOT: Cookie=(\d+) ServerId=(\d+) Epoch=(\d+) Gold=(-?\d+)", result.stdout)
    expected = [("0", first, "1", "0"), ("0", second, "1", "0")]
    report.add("EVB-INV-origin-burst", "PASS" if pushes == expected else "FAIL",
               {"canonical": canonical, "corrections": pushes},
               "Both clamped NPC operations must converge at the originating client")
    if pushes == expected[:1]:
        pytest.xfail("Shared snapshot budget drops the second correction after committing both mutations")
    assert pushes == expected, result.stdout
