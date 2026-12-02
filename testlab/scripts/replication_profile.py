"""Profile ordinary movement replication over real TestLab loopback connections."""

import argparse
import json
from pathlib import Path
import subprocess
import sys
import time

TESTLAB_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TESTLAB_ROOT))

from lab.monitor import ResourceMonitor  # noqa: E402
from lab.server import DedicatedServer  # noqa: E402
from scripts.server_soak import HEADLESS, _client_cmd, sample_replication_stats  # noqa: E402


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
                if proc.wait(timeout=10) != 0:
                    raise RuntimeError(path.read_text("utf-8", "replace")[-1500:])
            if "Couldn't parse" in server.log_text():
                raise RuntimeError("server reported a packet parse error")
        finally:
            for proc, _ in clients:
                if proc.poll() is None:
                    proc.kill()
                proc.wait(timeout=5)

    result = {
        "clients": client_count,
        "actors": actor_count,
        "measure_seconds": seconds,
        "process": monitor.summary(),
        "process_samples": monitor.samples,
        "transport_samples": peers_at_samples,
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
    if not 1 <= args.actors <= 128 or args.seconds < 4 or args.seconds % 2:
        parser.error("use 1–128 actors and an even measurement duration of at least four seconds")
    print(json.dumps(run_profile(args.clients, args.actors, args.seconds, args.out.resolve()), indent=2))


if __name__ == "__main__":
    main()
