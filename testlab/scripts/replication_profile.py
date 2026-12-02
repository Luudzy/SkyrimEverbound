"""Profile ordinary movement replication over real TestLab loopback connections."""

import argparse
import ctypes
import json
import math
from pathlib import Path
import re
import statistics
import subprocess
import sys
import time

TESTLAB_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TESTLAB_ROOT))

from lab.monitor import ResourceMonitor  # noqa: E402
from lab.server import DedicatedServer  # noqa: E402
from scripts.server_soak import HEADLESS, _client_cmd, sample_replication_stats  # noqa: E402


PROFILE_BATCH = re.compile(r"\[client\] PROFILE_BATCH tick=(\d+) counter=(\d+)")


def read_counter(function) -> int:
    counter = ctypes.c_int64()
    if not function(ctypes.byref(counter)):
        raise OSError("Windows performance counter unavailable")
    return counter.value


def read_batches(path: Path) -> list[tuple[int, int]]:
    return [(int(tick), int(counter)) for tick, counter in PROFILE_BATCH.findall(path.read_text("utf-8", "replace"))]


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
        latencies = sorted((received[tick] - captures[tick]) * 1000 / frequency for tick in received)
        if not latencies or latencies[0] < 0:
            raise RuntimeError(f"{path.name}: missing or invalid source-to-relay measurements")

        observers.append({
            "log": path.name,
            "received_full_batches": len(latencies),
            "missing_full_batches": len(captures) - len(latencies),
            "duplicate_full_batches": duplicates,
            "min_ms": round(latencies[0], 3),
            "median_ms": round(statistics.median(latencies), 3),
            "p95_ms": round(latencies[math.ceil(0.95 * len(latencies)) - 1], 3),
            "max_ms": round(latencies[-1], 3),
        })
    return {
        "counter_frequency_hz": frequency,
        "window_start_counter": start,
        "window_end_counter": end,
        "source_batches": len(captures),
        "observers": observers,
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


def run_profile(client_count: int, actor_count: int, seconds: int, out: Path) -> dict:
    if not HEADLESS.is_file():
        raise FileNotFoundError("Build the matching TestLab headless client")
    frequency = read_counter(ctypes.windll.kernel32.QueryPerformanceFrequency)
    clients = []
    peers_at_samples = []
    with DedicatedServer(out / "server") as server:
        def start(mode: str) -> None:
            path = out / f"client-{len(clients)}.log"
            command = _client_cmd(server.port, server.password, mode, (seconds + 35) * 1000)
            command.extend(("--claim-id", str(actor_count)))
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

            if server.quit_graceful() != 0:
                raise RuntimeError("server did not shut down cleanly")
            for proc, path in clients:
                code = proc.wait(timeout=10)
                output = path.read_text("utf-8", "replace")
                if code != 0 or "OnConsume: failed to parse packet" in output:
                    raise RuntimeError(f"{path.name}: invalid profile client result ({code}): {output[-1500:]}")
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
    (out / "replication_profile.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--clients", type=int, choices=range(2, 9), required=True)
    parser.add_argument("--actors", type=int, required=True)
    parser.add_argument("--seconds", type=int, default=8)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    if not 1 <= args.actors <= 128 or not 4 <= args.seconds <= 300 or args.seconds % 2:
        parser.error("use 1–128 actors and an even measurement duration of 4–300 seconds")
    print(json.dumps(run_profile(args.clients, args.actors, args.seconds, args.out.resolve()), indent=2))


if __name__ == "__main__":
    main()
