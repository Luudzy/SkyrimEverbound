"""QER pilot (MQ104 quest-created actors): canonical identity (quest, alias, instance, generation), driven by the headless
client on loopback. Several clients that run the same quest alias fill must map to ONE server entity; different aliases,
forged provenance, quest restarts and respawns must NOT be merged."""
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


def _run(port, mode, timeout_ms=8000):
    return subprocess.run(_args(port, mode, timeout_ms), capture_output=True, text=True, timeout=40)


def _responses(out):
    return [(int(c), int(s), int(e), int(o)) for c, s, e, o in RESP.findall(out)]


@pytest.fixture
def qer_server(run_dir):
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built (xmake -P testlab/headless)")
    srv = DedicatedServer(run_dir / "server-qer", extra={"General": {"sLogLevel": "debug"}, "Gameplay": {"bAutoPartyJoin": "true"}})
    srv.password = ""
    srv.start()
    yield srv
    srv.stop()


def _hold(port, mode):
    p = subprocess.Popen(_args(port, mode, 14000), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    time.sleep(2.0)  # let it register
    return p


def _finish(p):
    try:
        out, _ = p.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        p.kill()
        out, _ = p.communicate()
    return out


@pytest.mark.server
def test_same_alias_on_two_party_members_is_one_entity(qer_server, report):
    a = _hold(qer_server.port, "qer-party-hold:25:ef0:a27cc")
    b = _run(qer_server.port, "qer-party-reg:25:123:a27cc")
    out_a = _finish(a)
    ra, rb = _responses(out_a), _responses(b.stdout)
    time.sleep(2.5)
    passed = len(ra) == 1 and len(rb) == 1 and ra[0][1] == rb[0][1] and ra[0][3] == 1 and rb[0][3] == 0
    report.add("QER-same-alias-two-clients", "PASS" if passed else "FAIL", {"a": ra, "b": rb},
               "the second client adopts the canonical entity as a replica holder (Owner=0)")
    assert len(ra) == 1 and len(rb) == 1, (out_a, b.stdout)
    assert ra[0][1] == rb[0][1], "both clients must map to the same server entity"
    assert ra[0][3] == 1 and rb[0][3] == 0, "first registrant owns, second adopts"


@pytest.mark.server
def test_different_aliases_sharing_an_npc_base_stay_distinct(qer_server, report):
    a = _hold(qer_server.port, "qer-hold:25:ef0:a27cc")  # Soldier1
    b = _run(qer_server.port, "qer-reg:44:ef1:a27cc")  # Soldier6 shares the base 0xA27CC
    out_a = _finish(a)
    ra, rb = _responses(out_a), _responses(b.stdout)
    passed = len(ra) == 1 and len(rb) == 1 and ra[0][1] != rb[0][1] and rb[0][3] == 1
    report.add("QER-different-aliases-same-base", "PASS" if passed else "FAIL", {"a": ra, "b": rb}, "aliases are never merged by NPC base")
    assert passed, (ra, rb)


@pytest.mark.server
def test_forged_alias_provenance_is_ignored(qer_server, report):
    a = _hold(qer_server.port, "qer-hold:999:ef0:a27cc")
    b = _run(qer_server.port, "qer-reg:999:123:a27cc")
    out_a = _finish(a)
    ra, rb = _responses(out_a), _responses(b.stdout)
    time.sleep(2.5)
    log = qer_server.log_text()
    ignored = len(re.findall(r"Ignored unverified quest provenance", log))
    passed = len(ra) == 1 and len(rb) == 1 and ra[0][1] != rb[0][1] and rb[0][3] == 1 and ignored >= 2
    report.add("QER-forged-alias", "PASS" if passed else "FAIL", {"a": ra, "b": rb, "ignored": ignored}, "unknown alias gives no canonical identity")
    assert passed, (ra, rb, ignored)


@pytest.mark.server
def test_local_ref_reuse_for_another_alias_is_not_adopted(qer_server, report):
    a = _hold(qer_server.port, "qer-hold:25:ef0:a27cc")
    b = _run(qer_server.port, "qer-reg:30:ef0:a4a3b")  # same local ref id EF0 on another client, other alias and base
    out_a = _finish(a)
    ra, rb = _responses(out_a), _responses(b.stdout)
    passed = len(ra) == 1 and len(rb) == 1 and ra[0][1] != rb[0][1] and rb[0][3] == 1
    report.add("QER-local-ref-reuse", "PASS" if passed else "FAIL", {"a": ra, "b": rb}, "dynamic FormID reuse is never an identity")
    assert passed, (ra, rb)


@pytest.mark.server
def test_quest_restart_opens_a_new_instance(qer_server, report):
    r = _run(qer_server.port, "qer-restart:25:ef0:a27cc", timeout_ms=12000)
    rs = _responses(r.stdout)
    # 1st (pending run 1) and 2nd (run 1 started) are the same actor; 3rd (after the stop: run 2) is a new entity.
    passed = r.returncode == 0 and len(rs) == 3 and rs[0][1] == rs[1][1] and rs[2][1] != rs[0][1]
    report.add("QER-quest-restart", "PASS" if passed else "FAIL", {"responses": rs}, "a restarted quest never reuses the previous run's entity")
    assert r.returncode == 0, r.stdout
    assert len(rs) == 3, r.stdout
    assert rs[0][1] == rs[1][1], "pre-start registration and the same run must map to one entity"
    assert rs[2][1] != rs[0][1], "a new quest instance must create a new entity"


@pytest.mark.server
def test_same_reference_reported_alive_after_death_is_not_a_respawn(qer_server, report):
    r = _run(qer_server.port, "qer-stale:25:ef1:a27cc", timeout_ms=10000)
    rs = _responses(r.stdout)
    time.sleep(2.5)
    log = qer_server.log_text()
    respawned = bool(re.search(r"Quest alias Soldier1 \(25\) respawned", log))
    noted = "not a respawn" in log
    passed = r.returncode == 0 and len(rs) == 2 and rs[0][1] == rs[1][1] and not respawned and noted
    report.add("QER-stale-death-not-respawn", "PASS" if passed else "FAIL", {"responses": rs, "respawn_logged": respawned, "noted": noted}, "same reference alive after dead is a state correction, not a new generation")
    assert passed, (rs, respawned, noted)


@pytest.mark.server
def test_respawn_after_death_starts_a_new_generation(qer_server, report):
    r = _run(qer_server.port, "qer-respawn:25:ef0:a27cc", timeout_ms=10000)
    rs = _responses(r.stdout)
    time.sleep(2.5)
    log = qer_server.log_text()
    respawned = bool(re.search(r"Quest alias Soldier1 \(25\) respawned", log))
    passed = r.returncode == 0 and len(rs) == 2 and rs[0][1] != rs[1][1] and respawned
    report.add("QER-respawn-generation", "PASS" if passed else "FAIL", {"responses": rs, "respawn_logged": respawned}, "a dead alias actor respawned by the quest is a new generation")
    assert passed, (rs, respawned)


@pytest.mark.server
def test_reconnect_after_entity_removal_creates_a_fresh_owner(qer_server, report):
    first = _run(qer_server.port, "qer-reg:25:ef0:a27cc")
    time.sleep(1.0)
    second = _run(qer_server.port, "qer-reg:25:ef0:a27cc")
    r1, r2 = _responses(first.stdout), _responses(second.stdout)
    passed = len(r1) == 1 and len(r2) == 1 and r1[0][3] == 1 and r2[0][3] == 1
    report.add("QER-reconnect", "PASS" if passed else "FAIL", {"first": r1, "second": r2}, "after the only owner left, a reconnect registers as owner again")
    assert passed, (r1, r2)


@pytest.mark.server
def test_independent_quest_restart_does_not_change_another_solo_run(qer_server, report):
    a = _hold(qer_server.port, "qer-scope-hold:25:ef0:a27cc")
    try:
        b = _run(qer_server.port, "qer-restart:25:123:a27cc")
    finally:
        out_a = _finish(a)
    a_responses, b_responses = _responses(out_a), _responses(b.stdout)
    a_ids = [r[1] for r in a_responses]
    b_ids = [r[1] for r in b_responses]
    passed = (b.returncode == 0 and len(a_ids) == 2 and len(b_ids) == 3 and
              a_ids[0] == a_ids[1] and b_ids[0] == b_ids[1] != b_ids[2] and
              not set(a_ids).intersection(b_ids) and all(r[3] for r in a_responses + b_responses))
    report.add("QER-independent-solo-runs", "PASS" if passed else "FAIL",
               {"a": a_responses, "b": b_responses}, "Solo runs have separate actors and start/stop state")
    assert passed, (out_a, b.stdout)


@pytest.mark.server
def test_qer_registration_preserves_confirmed_actor_state(qer_server, report):
    result = _run(qer_server.port, "qer-state:25:ef0:a27cc")
    responses = _responses(result.stdout)
    state = re.findall(r"QER_STATE: Gold=(\d+) Health=([\d.]+) Dead=(\d+)", result.stdout)
    same_actor = len(responses) == 2 and responses[0][1:] == responses[1][1:]
    passed = result.returncode == 0 and same_actor and state == [("3", "77", "0")]
    report.add("QER-registration-preserves-state", "PASS" if passed else "FAIL",
               {"responses": responses, "state": state}, "Re-registering a live binding preserves canonical state")
    assert passed, result.stdout + result.stderr


@pytest.mark.server
def test_qer_registration_reflects_signed_health_changes(qer_server, report):
    result = _run(qer_server.port, "qer-health-state:25:ef0:a27cc")
    responses = _responses(result.stdout)
    health = re.findall(r"QER_HEALTH: Cookie=(\d+) Health=([-\d.]+)", result.stdout)
    same_binding = len(responses) == 3 and all(response[1:] == responses[0][1:] for response in responses)
    expected = [("501", "100"), ("502", "75"), ("503", "85")]
    passed = result.returncode == 0 and same_binding and health == expected
    report.add("QER-signed-health-mirror", "PASS" if passed else "FAIL",
               {"responses": responses, "health": health}, "Damage subtracts and healing adds on the same actor binding")
    assert passed, result.stdout + result.stderr


@pytest.mark.server
def test_health_broadcast_bounds_overheal_floor_dead_and_missing_key(qer_server, report):
    """EVB-HEALTH-02: server mirror clamps overheal to max HP, floors negative drift at 0,
    rejects health deltas on confirmed dead actors, and never synthesizes key 24 when absent."""
    edges = _run(qer_server.port, "qer-health-edges:25:ef1:a27cc")
    edge_responses = _responses(edges.stdout)
    edge_health = re.findall(r"QER_HEALTH: Cookie=(\d+) Health=([-\d.]+) Dead=(\d)", edges.stdout)
    expected_edges = [
        ("501", "100", "0"),
        ("502", "75", "0"),
        ("503", "100", "0"),
        ("504", "0", "0"),
        ("505", "0", "1"),
    ]

    missing = _run(qer_server.port, "qer-health-missing-key:25:ef2:a27cc")
    missing_responses = _responses(missing.stdout)
    missing_keys = re.findall(r"QER_HEALTH_KEY: Cookie=(\d+) Present=(\d)", missing.stdout)
    expected_missing = [("501", "0"), ("502", "0")]

    passed = (
        edges.returncode == 0
        and len(edge_responses) == 5
        and edge_health == expected_edges
        and missing.returncode == 0
        and len(missing_responses) == 2
        and missing_keys == expected_missing
    )
    report.add(
        "HEALTH-mirror-bounds",
        "PASS" if passed else "FAIL",
        {"edge_health": edge_health, "missing_keys": missing_keys},
        "Server health mirror clamps overheal/floor, ignores dead targets, and preserves missing key 24",
    )
    assert passed, (edges.stdout, edges.stderr, missing.stdout, missing.stderr)


@pytest.mark.server
@pytest.mark.parametrize(
    "observer_enters_first, owner_kind",
    [
        pytest.param(True, "replica-hold", id="live-spawn"),
        pytest.param(False, "replica-hold", id="cell-entry"),
        pytest.param(False, "replica-hold-retired", id="retired-corpse"),
        pytest.param(False, "replica-hold-party", id="same-party"),
    ],
)
def test_qer_replication_and_handoff_stay_in_scope(qer_server, observer_enters_first, owner_kind):
    owner_args = _args(qer_server.port, f"qer-{owner_kind}:25:ef0:a27cc", 5500)
    observer_args = _args(qer_server.port, "qer-replica-observe", 9500)
    first, second = (observer_args, owner_args) if observer_enters_first else (owner_args, observer_args)
    with subprocess.Popen(first, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as first_process:
        time.sleep(2)
        with subprocess.Popen(second, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as second_process:
            first_out, second_out = _finish(first_process), _finish(second_process)
    owner, observer = (second_out, first_out) if observer_enters_first else (first_out, second_out)

    assigned = {cookie: server_id for cookie, server_id, _, is_owner in _responses(owner) if is_owner}
    expected_cookies = {501, 502, 506} if owner_kind == "replica-hold-retired" else {501, 506}
    assert set(assigned) == expected_cookies and len(set(assigned.values())) == len(assigned), owner
    ordinary_id = assigned.pop(506)
    quest_ids = set(assigned.values())
    spawns = {int(actor) for actor in re.findall(r"CharacterSpawnRequest: ServerId=(\d+)", observer)}
    transfers = {int(actor) for actor in re.findall(r"NotifyOwnershipTransfer: ServerId=(\d+)", observer)}
    movements = {int(actor) for actor in re.findall(r"QER_MOVEMENT: ServerId=(\d+)", observer)}
    actions = {int(actor) for actor in re.findall(r"QER_ACTION: ServerId=(\d+)", observer)}

    assert ordinary_id in spawns and ordinary_id in transfers, observer
    if observer_enters_first:
        assert ordinary_id in movements and ordinary_id in actions, observer
    if owner_kind == "replica-hold-party":
        assert quest_ids <= spawns and quest_ids <= transfers, observer
    else:
        assert quest_ids.isdisjoint(spawns | transfers | movements | actions), observer


@pytest.fixture
def qer_server_manual_party(run_dir):
    if not HEADLESS.exists():
        pytest.skip("BLOCKED: headless client not built (xmake -P testlab/headless)")
    srv = DedicatedServer(run_dir / "server-qer-manual-party", extra={"General": {"sLogLevel": "debug"}, "Gameplay": {"bAutoPartyJoin": "false"}})
    srv.password = ""
    srv.start()
    yield srv
    srv.stop()


@pytest.mark.server
def test_qer_independent_parties_stay_isolated_while_sharing_ordinary_actors(qer_server_manual_party):
    party_a_args = _args(qer_server_manual_party.port, "qer-replica-hold-party:25:ef0:a27cc", 5500)
    party_b_args = _args(qer_server_manual_party.port, "qer-replica-hold-party:25:123:a27cc", 9500)
    with subprocess.Popen(party_a_args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as proc_a:
        time.sleep(2)
        with subprocess.Popen(party_b_args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as proc_b:
            out_a, out_b = _finish(proc_a), _finish(proc_b)

    resp_a = {cookie: (server_id, is_owner) for cookie, server_id, _, is_owner in _responses(out_a)}
    resp_b = {cookie: (server_id, is_owner) for cookie, server_id, _, is_owner in _responses(out_b)}
    assert {501, 506} <= set(resp_a) and {501, 506} <= set(resp_b), (out_a, out_b)

    quest_a, owner_a = resp_a[501]
    quest_b, owner_b = resp_b[501]
    ordinary_a, ord_owner_a = resp_a[506]
    ordinary_b, ord_owner_b = resp_b[506]

    assert owner_a == 1 and owner_b == 1 and quest_a != quest_b, (resp_a, resp_b)
    assert ordinary_a == ordinary_b and ord_owner_a == 1 and ord_owner_b == 0, (resp_a, resp_b)

    for other_quest, out in ((quest_a, out_b), (quest_b, out_a)):
        spawns = {int(actor) for actor in re.findall(r"CharacterSpawnRequest: ServerId=(\d+)", out)}
        transfers = {int(actor) for actor in re.findall(r"NotifyOwnershipTransfer: ServerId=(\d+)", out)}
        movements = {int(actor) for actor in re.findall(r"QER_MOVEMENT: ServerId=(\d+)", out)}
        actions = {int(actor) for actor in re.findall(r"QER_ACTION: ServerId=(\d+)", out)}
        removes = {int(actor) for actor in re.findall(r"QER_REMOVE: ServerId=(\d+)", out)}
        assert other_quest not in (spawns | transfers | movements | actions | removes), out

    transfers_b = {int(actor) for actor in re.findall(r"NotifyOwnershipTransfer: ServerId=(\d+)", out_b)}
    assert ordinary_a in transfers_b, out_b


@pytest.mark.server
def test_qer_out_of_scope_inventory_health_and_magic_interactions_are_rejected(qer_server_manual_party):
    owner_args = _args(qer_server_manual_party.port, "qer-interact-owner:25:ef0:a27cc", 10000)
    with subprocess.Popen(owner_args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as owner_proc:
        owner_lines = []
        soldier_id = None
        deadline = time.time() + 8.0
        while time.time() < deadline and soldier_id is None:
            line = owner_proc.stdout.readline()
            if not line:
                break
            owner_lines.append(line)
            m = RESP.search(line)
            if m and int(m.group(1)) == 501:
                soldier_id = int(m.group(2))
        assert soldier_id is not None, "".join(owner_lines)

        intruder_args = _args(qer_server_manual_party.port, "qer-interact-intruder", 5000) + ["--claim-id", str(soldier_id)]
        intruder = subprocess.run(intruder_args, capture_output=True, text=True, timeout=20)
        rest_out = _finish(owner_proc)

    owner_out = "".join(owner_lines) + rest_out
    assert intruder.returncode == 0, intruder.stdout + intruder.stderr
    assert "QER_INTRUSION:" not in owner_out, owner_out
    state = re.findall(r"QER_STATE: Gold=(\d+) Health=([\d.]+) Dead=(\d+)", owner_out)
    assert state == [("5", "100", "0")], owner_out


@pytest.mark.server
def test_qer_party_join_leader_change_leave_and_disband_reconcile_scope(qer_server_manual_party):
    host_args = _args(qer_server_manual_party.port, "qer-party-lifecycle-host:25:ef0:a27cc", 8000)
    guest_args = _args(qer_server_manual_party.port, "qer-party-lifecycle-guest", 9000)
    with subprocess.Popen(host_args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as host_proc:
        time.sleep(2.0)
        with subprocess.Popen(guest_args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True) as guest_proc:
            host_out, guest_out = _finish(host_proc), _finish(guest_proc)

    host_assigned = {cookie: server_id for cookie, server_id, _, is_owner in _responses(host_out) if is_owner}
    assert 501 in host_assigned, host_out
    soldier_id = host_assigned[501]

    guest_spawns = {int(actor) for actor in re.findall(r"CharacterSpawnRequest: ServerId=(\d+)", guest_out)}
    guest_transfers = {int(actor) for actor in re.findall(r"NotifyOwnershipTransfer: ServerId=(\d+)", guest_out)}
    guest_removes = {int(actor) for actor in re.findall(r"QER_REMOVE: ServerId=(\d+)", guest_out)}
    host_transfers = {int(actor) for actor in re.findall(r"NotifyOwnershipTransfer: ServerId=(\d+)", host_out)}
    host_removes = {int(actor) for actor in re.findall(r"QER_REMOVE: ServerId=(\d+)", host_out)}

    assert soldier_id in guest_spawns, (host_out, guest_out)
    assert soldier_id in guest_transfers, (host_out, guest_out)
    assert soldier_id in host_removes and soldier_id not in host_transfers, host_out
    assert soldier_id in guest_removes, guest_out

