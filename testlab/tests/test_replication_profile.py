"""Check the replication profile oracle and the seeded loopback fault path."""

import pytest

from lab.netsim import ChannelConfig
from lab.udp_faults import Direction
from scripts.replication_profile import HEADLESS, handoff_latency, relay_latency, run_profile


def write_batches(path, batches):
    path.write_text(
        "".join(f"[client] PROFILE_BATCH tick={tick} counter={counter}\n" for tick, counter in batches),
        encoding="utf-8",
    )


def test_relay_latency_counts_reordered_duplicate_and_missing_batches(tmp_path):
    source = tmp_path / "source.log"
    observer = tmp_path / "observer.log"
    steady_batches = [(tick, 1000 + (tick - 2) * 100) for tick in range(2, 8)]
    write_batches(source, [(1, 990), *steady_batches, (8, 2000)])
    write_batches(observer, [(1, 995), (3, 1120), (2, 1010), (2, 1030), (4, 1240), (8, 2001)])

    result = relay_latency(source, [observer], frequency=1000, start=1000, seconds=1)

    assert result["source_batches"] == 6
    assert result["observers"] == [{
        "log": "observer.log",
        "received_full_batches": 3,
        "missing_full_batches": 3,
        "duplicate_full_batches": 1,
        "min_ms": 10,
        "median_ms": 20,
        "p95_ms": 40,
        "max_ms": 40,
    }]


def test_relay_latency_rejects_negative_elapsed_time(tmp_path):
    source = tmp_path / "source.log"
    observer = tmp_path / "observer.log"
    write_batches(source, [(tick, 1000 + tick * 100) for tick in range(6)])
    write_batches(observer, [(1, 1099)])

    with pytest.raises(RuntimeError, match="invalid source-to-relay measurements"):
        relay_latency(source, [observer], frequency=1000, start=1000, seconds=1)


@pytest.mark.parametrize("failure", ["", "missing movement", "different successor"])
def test_handoff_latency_requires_every_observer_and_correct_successor(tmp_path, failure):
    grant_records = "PROFILE_GRANT actor=17 epoch=2 owner=21 counter=1010\n" \
                    "PROFILE_GRANT actor=18 epoch=2 owner=31 counter=1110\n"
    source = tmp_path / "source.log"
    first = tmp_path / "first.log"
    second = tmp_path / "second.log"
    source.write_text(
        "AuthenticationResponse: Type=kAccepted PlayerId=11\n" + grant_records
        + "PROFILE_RELEASE actor=17 epoch=1 counter=1000\n"
        + "PROFILE_RELEASE actor=18 epoch=1 counter=1100\n"
        + "PROFILE_RESUMED actor=17 epoch=2 counter=1035\n"
        + "PROFILE_RESUMED actor=18 epoch=2 counter=1120\n",
        encoding="utf-8",
    )
    first.write_text(
        "AuthenticationResponse: Type=kAccepted PlayerId=21\n" + grant_records
        + "PROFILE_RESUMED actor=18 epoch=2 counter=1125\n",
        encoding="utf-8",
    )
    second.write_text(
        "AuthenticationResponse: Type=kAccepted PlayerId=31\n" + grant_records
        + ("" if failure == "missing movement" else "PROFILE_RESUMED actor=17 epoch=2 counter=1040\n"),
        encoding="utf-8",
    )
    if failure == "different successor":
        data = second.read_text(encoding="utf-8")
        second.write_text(data.replace("owner=21", "owner=31"), encoding="utf-8")

    errors = {
        "missing movement": "missing or unexpected resumed movement",
        "different successor": "peers disagree about the new owner",
    }
    if failure:
        with pytest.raises(RuntimeError, match=errors[failure]):
            handoff_latency([first, second, source], actor_count=2, frequency=1000)
        return

    result = handoff_latency([first, second, source], actor_count=2, frequency=1000)
    assert result["successors"] == 2
    assert result["observers_per_actor"] == 2
    assert result["release_to_grant"]["p95_ms"] == 10
    assert result["release_to_observer_movement"]["median_ms"] == 30
    assert result["release_to_observer_movement"]["p95_ms"] == 40
    assert result["all_observers_resumed_ms"] == 125


@pytest.mark.parametrize("wrong_owner", [False, True])
def test_handoff_latency_follows_the_owner_in_a_second_round(tmp_path, wrong_owner):
    source = tmp_path / "source.log"
    observer = tmp_path / "observer.log"
    grants = (
        "PROFILE_GRANT actor=17 epoch=2 owner=21 counter=1010\n"
        "PROFILE_GRANT actor=17 epoch=3 owner=11 counter=2010\n"
    )
    second_release = "PROFILE_RELEASE actor=17 epoch=2 counter=2000\n"
    source.write_text(
        "AuthenticationResponse: Type=kAccepted PlayerId=11\n" + grants
        + "PROFILE_RELEASE actor=17 epoch=1 counter=1000\n"
        + "PROFILE_RESUMED actor=17 epoch=2 counter=1040\n"
        + (second_release if wrong_owner else ""),
        encoding="utf-8",
    )
    observer.write_text(
        "AuthenticationResponse: Type=kAccepted PlayerId=21\n" + grants
        + "PROFILE_RESUMED actor=17 epoch=3 counter=2080\n"
        + ("" if wrong_owner else second_release),
        encoding="utf-8",
    )
    if wrong_owner:
        with pytest.raises(RuntimeError, match="release sent by a player other than its current owner"):
            handoff_latency([observer, source], actor_count=1, frequency=1000, rounds=2)
        return

    result = handoff_latency([observer, source], actor_count=1, frequency=1000, rounds=2)
    assert result["transfers"] == 2
    assert result["rounds"] == [
        {"round": 1, "all_observers_resumed_ms": 40},
        {"round": 2, "all_observers_resumed_ms": 80},
    ]


def test_datagram_faults_distinguish_overtaking_from_duplicate_forwarding():
    config = ChannelConfig(latency_ms=10, jitter_ms=3, loss=0.5, duplicate=0.5, reorder=0.5, reorder_extra_ms=30)
    direction = Direction(seed=0, config=config)
    forwarded = []

    class Socket:
        def sendto(self, payload, address):
            forwarded.append((payload, address))

    destination = ("127.0.0.1", 23456)
    direction.send(0, b"delayed")
    direction.send(1, b"duplicated")
    direction.send(2, b"lost")
    direction.forward(10, Socket(), destination)
    assert forwarded == [(b"duplicated", destination)]
    direction.forward(11, Socket(), destination)
    direction.forward(50, Socket(), destination)
    assert forwarded == [(b"duplicated", destination), (b"duplicated", destination), (b"delayed", destination)]

    stats = direction.summary()
    assert stats["dropped_loss"] == stats["duplicates_forwarded"] == stats["overtaken"] == 1
    assert stats["in_flight"] == 0


@pytest.mark.server
@pytest.mark.parametrize("rounds", [1, 3])
def test_two_clients_resume_movement_after_handoff_with_seeded_datagram_faults(env, run_dir, rounds):
    if not env.server_exe or not HEADLESS.is_file():
        pytest.skip("BLOCKED: server and headless builds are required")

    result = run_profile(2, 4, 6, run_dir / "replication-faults", ownership_handoff=True, fault_seed=377,
                         handoff_rounds=rounds)
    handoff = result["ownership_handoff"]
    assert handoff["actors"] == 4
    assert handoff["transfers"] == 4 * rounds
    assert len(handoff["rounds"]) == rounds
    assert handoff["observers_per_actor"] == 1
    assert handoff["successors"] == min(2, rounds)
    assert result["datagram_faults"]["seed"] == 377
    assert len(result["datagram_faults"]["links"]) == 2


@pytest.mark.server
def test_shutdown_does_not_transfer_actors_when_owner_closes_first(env, run_dir):
    if not env.server_exe or not HEADLESS.is_file():
        pytest.skip("BLOCKED: server and headless builds are required")

    result = run_profile(2, 4, 4, run_dir / "shutdown-ownership", shutdown_observer_hold_ms=250)
    assert result["relay_latency"]["source_batches"] >= 24
