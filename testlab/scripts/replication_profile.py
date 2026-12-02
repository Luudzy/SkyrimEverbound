"""Profile ordinary movement replication over real TestLab loopback connections."""

import argparse
import ctypes
from contextlib import ExitStack
import json
import math
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time
from uuid import uuid4

TESTLAB_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TESTLAB_ROOT))

from lab.monitor import ResourceMonitor  # noqa: E402
from lab.netsim import ChannelConfig  # noqa: E402
from lab.udp_faults import LoopbackDatagrams  # noqa: E402
from lab.server import DedicatedServer  # noqa: E402
from scripts.server_soak import HEADLESS, _client_cmd, sample_replication_stats  # noqa: E402


DATAGRAM_FAULTS = ChannelConfig(
    latency_ms=30,
    jitter_ms=15,
    loss=0.04,
    duplicate=0.03,
    reorder=0.10,
    reorder_extra_ms=90,
)

PROFILE_BATCH = re.compile(r"\[client\] PROFILE_BATCH tick=(\d+) counter=(\d+)")


PROFILE_RELEASE = re.compile(r"PROFILE_RELEASE actor=(\d+) epoch=(\d+) counter=(\d+)")
PROFILE_GRANT = re.compile(r"PROFILE_GRANT actor=(\d+) epoch=(\d+) owner=(\d+) counter=(\d+)")
PROFILE_RESUMED = re.compile(r"PROFILE_RESUMED actor=(\d+) epoch=(\d+) counter=(\d+)")
PLAYER_ID = re.compile(r"AuthenticationResponse: Type=kAccepted[^\n]+\bPlayerId=(\d+)")


def read_counter(function) -> int:
    counter = ctypes.c_int64()
    if not function(ctypes.byref(counter)):
        raise OSError("Windows performance counter unavailable")
    return counter.value


def read_batches(path: Path) -> list[tuple[int, int]]:
    return [(int(tick), int(counter)) for tick, counter in PROFILE_BATCH.findall(path.read_text("utf-8", "replace"))]


def latency_summary(latencies: list[float]) -> dict:
    ordered = sorted(latencies)
    return {
        "min_ms": round(ordered[0], 3),
        "median_ms": round(statistics.median(ordered), 3),
        "p95_ms": round(ordered[math.ceil(0.95 * len(ordered)) - 1], 3),
        "max_ms": round(ordered[-1], 3),
    }


def relay_latency(source_log: Path, observer_logs: list[Path], frequency: int, start: int, seconds: int) -> dict:
    # The ordinary movement capture tick is relayed unchanged. QPC measures elapsed time on the same Windows host.
    end = start + seconds * frequency
    source = read_batches(source_log)
    captures = {tick: counter for tick, counter in source if start <= counter < end}
    if len(captures) < 6 * seconds or len({tick for tick, _ in source}) != len(source):
        raise RuntimeError("source trace does not describe a sustained workload with unique capture ticks")

    observers = []
    for path in observer_logs:
        received = {}
        duplicates = 0
        for tick, counter in read_batches(path):
            if tick not in captures:
                continue
            if tick in received:
                duplicates += 1
            else:
                received[tick] = counter
        latencies = [(received[tick] - captures[tick]) * 1000 / frequency for tick in received]
        if not latencies or min(latencies) < 0:
            raise RuntimeError(f"{path.name}: missing or invalid source-to-relay measurements")

        observers.append({
            "log": path.name,
            "received_full_batches": len(latencies),
            "missing_full_batches": len(captures) - len(latencies),
            "duplicate_full_batches": duplicates,
            **latency_summary(latencies),
        })
    return {
        "counter_frequency_hz": frequency,
        "window_start_counter": start,
        "window_end_counter": end,
        "source_batches": len(captures),
        "observers": observers,
    }


def handoff_latency(logs: list[Path], actor_count: int, frequency: int, rounds: int = 1) -> dict:
    traces = {}
    for path in logs:
        data = path.read_text("utf-8", "replace")
        players = PLAYER_ID.findall(data)
        if len(players) != 1 or int(players[0]) in traces:
            raise RuntimeError(f"{path.name}: missing or duplicate authenticated player ID")
        traces[int(players[0])] = data
    source_player = next(reversed(traces))
    releases = {}
    for player, data in traces.items():
        for actor, epoch, counter in PROFILE_RELEASE.findall(data):
            identity = int(actor), int(epoch) + 1
            if identity in releases:
                raise RuntimeError("duplicate ownership release")
            releases[identity] = player, int(counter)
    actors = {actor for actor, epoch in releases if epoch == 2}
    expected_releases = {(actor, epoch) for actor in actors for epoch in range(2, rounds + 2)}
    if len(actors) != actor_count or releases.keys() != expected_releases:
        raise RuntimeError("incomplete ownership releases for the actor epochs")

    grants_by_player = {}
    moves_by_player = {}
    for player, data in traces.items():
        grants = [(int(actor), int(epoch), int(owner), int(counter))
                  for actor, epoch, owner, counter in PROFILE_GRANT.findall(data)]
        granted = {(actor, epoch): (owner, counter) for actor, epoch, owner, counter in grants}
        if len(grants) != len(releases) or granted.keys() != expected_releases:
            raise RuntimeError(f"player {player}: missing or duplicate epoch-advanced ownership grants")
        grants_by_player[player] = granted

        moves = [(int(actor), int(epoch), int(counter)) for actor, epoch, counter in PROFILE_RESUMED.findall(data)]
        resumed = {(actor, epoch): counter for actor, epoch, counter in moves}
        if len(resumed) != len(moves):
            raise RuntimeError(f"player {player}: duplicate first movement records")
        moves_by_player[player] = resumed

    owners = {identity: owner for identity, (owner, _) in grants_by_player[source_player].items()}
    for (actor, epoch), (releasing_player, _) in releases.items():
        previous_owner = source_player if epoch == 2 else owners[actor, epoch - 1]
        if releasing_player != previous_owner:
            raise RuntimeError(f"actor {actor}: release sent by a player other than its current owner")
        owner = owners[actor, epoch]
        if owner == previous_owner or owner not in traces:
            raise RuntimeError("an ownership grant did not identify a connected successor")

    for player in traces:
        if any(grants_by_player[player][identity][0] != owner for identity, owner in owners.items()):
            raise RuntimeError(f"player {player}: peers disagree about the new owner")
        expected = {identity for identity, owner in owners.items() if owner != player}
        if set(moves_by_player[player]) != expected:
            raise RuntimeError(f"player {player}: missing or unexpected resumed movement")

    grant_elapsed = []
    move_elapsed = []
    last_move = 0
    per_round = []
    for round_number in range(1, rounds + 1):
        epoch = round_number + 1
        first_release = min(releases[actor, epoch][1] for actor in actors)
        if first_release < last_move:
            raise RuntimeError(f"round {round_number}: release before observers completed the previous round")
        for actor in actors:
            identity = actor, epoch
            owner = owners[identity]
            _, release_counter = releases[identity]
            grant_counter = grants_by_player[owner][identity][1]
            if grant_counter < release_counter:
                raise RuntimeError(f"actor {actor}: grant recorded before release")
            grant_elapsed.append((grant_counter - release_counter) * 1000 / frequency)
            for observer in traces.keys() - {owner}:
                observed_at = moves_by_player[observer][identity]
                if observed_at < grant_counter:
                    raise RuntimeError(f"actor {actor}: movement recorded before successor grant")
                move_elapsed.append((observed_at - release_counter) * 1000 / frequency)
                last_move = max(last_move, observed_at)
        per_round.append({
            "round": round_number,
            "all_observers_resumed_ms": round((last_move - first_release) * 1000 / frequency, 3),
        })

    return {
        "actors": len(actors),
        "transfers": len(releases),
        "rounds": per_round,
        "observers_per_actor": len(traces) - 1,
        "successors": len(set(owners.values())),
        "release_to_grant": latency_summary(grant_elapsed),
        "release_to_observer_movement": latency_summary(move_elapsed),
        "all_observers_resumed_ms": max(sample["all_observers_resumed_ms"] for sample in per_round),
    }


def wait_for_clients(clients, markers) -> None:
    deadline = time.monotonic() + 12
    while time.monotonic() < deadline:
        outputs = [path.read_text("utf-8", "replace") for _, path in clients]
        if any(proc.poll() is not None for proc, _ in clients):
            raise RuntimeError(f"profile client exited: {[out[-750:] for out in outputs]}")
        if all(marker in output for marker, output in zip(markers, outputs)):
            return
        time.sleep(0.05)
    raise TimeoutError(f"profile client markers missing: {[out[-750:] for out in outputs]}")


def run_profile(client_count: int, actor_count: int, seconds: int, out: Path,
                ownership_handoff: bool = False, fault_seed: int | None = None,
                shutdown_observer_hold_ms: int = 0, handoff_rounds: int = 1) -> dict:
    if not 1 <= handoff_rounds <= 16 or (handoff_rounds > 1 and not ownership_handoff):
        raise ValueError("use 1–16 handoff rounds and enable ownership_handoff for repeated transfers")
    if not HEADLESS.is_file():
        raise FileNotFoundError("Build the matching TestLab headless client")
    frequency = read_counter(ctypes.windll.kernel32.QueryPerformanceFrequency)
    clients = []
    peers_at_samples = []
    release_file = f"release-{uuid4().hex}" if ownership_handoff else None
    with DedicatedServer(out / "server") as server, ExitStack() as resources:
        relay = None
        if fault_seed is not None:
            relay = resources.enter_context(LoopbackDatagrams(server.port, client_count, fault_seed, DATAGRAM_FAULTS))
        def start(mode: str) -> None:
            index = len(clients)
            path = out / f"client-{index}.log"
            port = relay.links[index].port if relay else server.port
            transfer_budget = 12 * handoff_rounds if release_file else 0
            command = _client_cmd(port, server.password, mode, (seconds + 35 + transfer_budget) * 1000)
            command.extend(("--claim-id", str(actor_count)))
            if release_file:
                command.extend(("--profile-release-file", release_file))
            if mode == "replication-observer" and shutdown_observer_hold_ms:
                command.extend(("--profile-shutdown-hold-ms", str(shutdown_observer_hold_ms)))
            with path.open("wb") as log:
                proc = subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT, cwd=out)
            clients.append((proc, path))

        try:
            for _ in range(client_count - 1):
                start("replication-observer")
            wait_for_clients(clients, ["AuthenticationResponse: Type=kAccepted"] * len(clients))
            start("replication-source")
            wait_for_clients(clients, [
                *[f"PROFILE_OBSERVED actors={actor_count}\n"] * (client_count - 1),
                f"PROFILE_SOURCE actors={actor_count}\n",
            ])

            # Wait for transport rate estimates to include steady movement traffic.
            time.sleep(3)
            with ResourceMonitor(server.proc.pid) as monitor:
                start_time = time.monotonic()
                start_counter = read_counter(ctypes.windll.kernel32.QueryPerformanceCounter)
                for second in range(2, seconds + 1, 2):
                    time.sleep(max(0, start_time + second - time.monotonic()))
                    entities, peers = sample_replication_stats(server)
                    if entities["players"] != client_count or entities["actors"] != actor_count:
                        raise RuntimeError(f"unexpected replication population: {entities}")
                    if len({peer["player"] for peer in peers}) != client_count:
                        raise RuntimeError(f"peer transport coverage incomplete: {peers}")
                    if sum(peer["tx_bytes_per_s"] for peer in peers) <= 0 or sum(peer["rx_bytes_per_s"] for peer in peers) <= 0:
                        raise RuntimeError(f"missing movement traffic during the sample: {peers}")
                    peers_at_samples.append({
                        "elapsed_s": round(time.monotonic() - start_time, 3),
                        "entities": entities,
                        "peers": peers,
                    })

            if release_file:
                for round_number in range(1, handoff_rounds + 1):
                    marker_file = release_file if round_number == 1 else f"{release_file}.{round_number}"
                    (out / marker_file).touch(exist_ok=False)
                    wait_for_clients(clients, [f"PROFILE_HANDOFF_READY round={round_number}\n"] * len(clients))
                time.sleep(3)
                entities, handoff_peers = sample_replication_stats(server)
                if entities["players"] != client_count or entities["actors"] != actor_count:
                    raise RuntimeError(f"population changed during transfer: {entities}")

            if server.quit_graceful() != 0:
                raise RuntimeError("server did not shut down cleanly")
            for proc, path in clients:
                code = proc.wait(timeout=10)
                output = path.read_text("utf-8", "replace")
                if code != 0 or "OnConsume: failed to parse packet" in output:
                    raise RuntimeError(f"{path.name}: invalid profile client result ({code}): {output[-1500:]}")
                after_notice = output.partition("[client] ServerShutdownNotice")[2]
                transfers = [line for line in after_notice.splitlines() if "NotifyOwnershipTransfer:" in line]
                if transfers:
                    raise RuntimeError(f"{path.name}: ownership transferred during shutdown: {transfers}")
            if "Couldn't parse" in server.log_text():
                raise RuntimeError("server reported a packet parse error")
        finally:
            for proc, _ in clients:
                if proc.poll() is None:
                    proc.kill()
                proc.wait(timeout=5)

    logs = [path for _, path in clients]
    result = {
        "clients": client_count,
        "actors": actor_count,
        "measure_seconds": seconds,
        "process": monitor.summary(),
        "process_samples": monitor.samples,
        "transport_samples": peers_at_samples,
        "relay_latency": relay_latency(logs[-1], logs[:-1], frequency, start_counter, seconds),
    }
    if release_file:
        result["ownership_handoff"] = handoff_latency(logs, actor_count, frequency, handoff_rounds)
        result["ownership_handoff"]["transport_after"] = handoff_peers
    if relay:
        faults = relay.summary()
        directions = [direction for link in faults["links"] for direction in link.values()]
        for field in ("dropped_loss", "duplicates_forwarded", "overtaken"):
            if not any(direction[field] for direction in directions):
                raise RuntimeError(f"fault profile did not observe any {field} events")
        result["datagram_faults"] = faults
    (out / "replication_profile.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--clients", type=int, choices=range(2, 9), required=True)
    parser.add_argument("--actors", type=int, required=True)
    parser.add_argument("--seconds", type=int, default=8)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--ownership-handoff", action="store_true", help="Relinquish all actors after the steady window.")
    parser.add_argument("--handoff-rounds", type=int, choices=range(1, 17), default=1,
                        help="Number of consecutive ownership transfers per actor.")
    parser.add_argument("--fault-seed", type=int, help="Apply seeded loss, duplication, jitter and reordering to loopback UDP.")
    args = parser.parse_args()
    if not 1 <= args.actors <= 128 or not 4 <= args.seconds <= 300 or args.seconds % 2:
        parser.error("use 1–128 actors and an even measurement duration of 4–300 seconds")
    if args.handoff_rounds > 1 and not args.ownership_handoff:
        parser.error("--handoff-rounds requires --ownership-handoff for repeated transfers")
    result = run_profile(args.clients, args.actors, args.seconds, args.out.resolve(), args.ownership_handoff,
                         args.fault_seed, handoff_rounds=args.handoff_rounds)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
