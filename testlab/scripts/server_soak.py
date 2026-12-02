"""Loopback dedicated-server soak test using DedicatedServer, ResourceMonitor, and everbound_headless.exe.

Runs N simultaneous headless clients (split between steady hold clients and reconnecting churn
workers) over loopback (127.0.0.1) for a configurable duration while sampling server CPU, RSS,
and threads. Fails if the server dies, 'Couldn't parse' appears in the server log, RSS growth
or thread count exceeds limits, or connected hold clients do not receive ServerShutdownNotice
(grace_ms=500) on graceful /quit.

Note: Does NOT cover QA-013 (NPC/ID churn) or 24-hour endurance runs.
"""
from __future__ import annotations

import argparse
import os
import json
import re
import subprocess
import sys
import threading
import time
from pathlib import Path

TESTLAB_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TESTLAB_ROOT))

from lab.discover import BUILD  # noqa: E402
from lab.monitor import ResourceMonitor  # noqa: E402
from lab.server import DedicatedServer  # noqa: E402

HEADLESS = (
    TESTLAB_ROOT
    / "headless"
    / "build"
    / "windows"
    / "x64"
    / "releasedbg"
    / "everbound_headless.exe"
)
MIB = 1024 * 1024
CONSOLE_INJECT_TIMEOUT_S = 3.0
CONSOLE_SAMPLE_TIMEOUT_S = 4.0
REPLICATION_STATS = re.compile(
    r"\[ReplicationStats\] sample=(\d+) players=(\d+) live=(\d+) slots=(\d+) actors=(\d+) objects=(\d+) inventories=(\d+)"
)
ENTITY_FIELDS = ("players", "live", "slots", "actors", "objects", "inventories")
REPLICATION_PEER = re.compile(
    r"\[ReplicationPeer\] sample=(\d+) player=(\d+) rtt_ms=(-?\d+) "
    r"tx_bps=(\d+\.\d+) rx_bps=(\d+\.\d+) pending_reliable=(\d+)"
)


ALLOCATOR_STATS = re.compile(
    r"\[AllocatorStats\] sample=(\d+) visited=([01]) areas=(\d+) used_blocks=(\d+) "
    r"used_block_bytes=(\d+) committed_bytes=(\d+) reserved_bytes=(\d+) elapsed_us=(\d+)"
)
ALLOCATOR_FIELDS = ("areas", "used_blocks", "used_block_bytes", "committed_bytes", "reserved_bytes", "elapsed_us")


def _console_sample(server: DedicatedServer, command: str, pattern: re.Pattern) -> tuple[str, tuple, str]:
    sample_id = str(time.monotonic_ns())
    helper = TESTLAB_ROOT / "lab" / "console_quit.py"
    subprocess.run(
        [sys.executable, str(helper), str(server.proc.pid), f"/{command} {sample_id}"],
        check=True, capture_output=True, text=True, timeout=CONSOLE_INJECT_TIMEOUT_S,
    )
    deadline = time.monotonic() + CONSOLE_SAMPLE_TIMEOUT_S
    while time.monotonic() < deadline:
        log = server.log_text()
        for match in pattern.finditer(log):
            request, *values = match.groups()
            if request == sample_id:
                return sample_id, tuple(values), log
        time.sleep(0.05)
    raise TimeoutError(f"server did not log a {command} sample")


def sample_replication_stats(server: DedicatedServer) -> tuple[dict[str, int], list[dict]]:
    sample_id, values, log = _console_sample(server, "replicationstats", REPLICATION_STATS)
    peers = [
        {"player": int(player), "rtt_ms": int(rtt) if int(rtt) >= 0 else None,
         "tx_bytes_per_s": float(tx), "rx_bytes_per_s": float(rx),
         "pending_reliable_bytes": int(pending)}
        for token, player, rtt, tx, rx, pending in REPLICATION_PEER.findall(log)
        if token == sample_id
    ]
    return dict(zip(ENTITY_FIELDS, map(int, values))), peers


def sample_allocator_stats(server: DedicatedServer) -> dict[str, int]:
    _, (visited, *values), _ = _console_sample(server, "allocatorstats", ALLOCATOR_STATS)
    sample = dict(zip(ALLOCATOR_FIELDS, map(int, values)))
    if visited != "1" or not 0 <= sample["used_block_bytes"] <= sample["committed_bytes"] <= sample["reserved_bytes"]:
        raise ValueError(f"invalid default heap area sample: {sample}")
    return sample


def _client_cmd(port: int, password: str, mode: str, timeout_ms: int) -> list[str]:
    return [
        str(HEADLESS),
        "--host",
        "127.0.0.1",
        "--port",
        str(port),
        "--password",
        password,
        "--mode",
        mode,
        "--timeout-ms",
        str(timeout_ms),
    ]


def _run_client_cycle(
    port: int, password: str, timeout_ms: int, mode: str, worker_idx: int
) -> tuple[bool, int | None, str]:
    cmd = _client_cmd(port, password, mode, timeout_ms)
    if mode == "inv-origin-converge":
        # This oracle uses the assignment epoch for three requests. Separate its actors and cells across workers.
        cmd.extend(("--claim-id", str(worker_idx)))
    proc_timeout = max(10.0, timeout_ms / 1000.0 + 5.0)
    try:
        res = subprocess.run(
            cmd, capture_output=True, text=True, timeout=proc_timeout
        )
        ok = res.returncode == 0
        tail = (res.stdout or res.stderr or "").strip()[-240:]
        return ok, res.returncode, tail
    except subprocess.TimeoutExpired:
        return False, None, f"client subprocess timed out after {proc_timeout:.1f}s"
    except OSError as exc:
        return False, None, f"client launch error: {exc}"


def run_soak(
    clients: int = 4,
    hold_clients: int | None = None,
    duration: float = 60.0,
    interval: float = 1.0,
    max_rss_growth_mib: float = 64.0,
    max_threads: int = 64,
    max_handles_growth: int = 256,
    client_timeout_ms: int = 5000,
    pause_ms: int = 50,
    churn_modes: tuple[str, ...] = ("valid",),
    run_dir: Path | None = None,
    recovery_s: float = 0.0,
    sample_entities: bool = False,
    sample_allocator: bool = False,
) -> dict:
    if not HEADLESS.exists():
        raise FileNotFoundError(f"headless client not found at {HEADLESS}")
    for bin_name in ("SkyrimTogetherServer.exe", "STServer.dll"):
        if not (BUILD / bin_name).exists():
            raise FileNotFoundError(f"server binary not found at {BUILD / bin_name}")

    if clients < 1:
        raise ValueError("--clients must be >= 1")
    if recovery_s < 0:
        raise ValueError("--recovery must be >= 0")
    n_hold = hold_clients if hold_clients is not None else max(1, clients // 2)
    n_hold = max(0, min(n_hold, clients))
    n_churn = clients - n_hold
    worker_join_timeout = max(10.0, client_timeout_ms / 1000.0 + 5.0)
    # The hold clients must survive worker joins, samples, and the shutdown command.
    # Baseline sampling runs before they start. The other two sample phases may delay exit.
    sample_commands = 2 * (int(sample_entities) + int(sample_allocator))
    sample_budget = sample_commands * (CONSOLE_INJECT_TIMEOUT_S + CONSOLE_SAMPLE_TIMEOUT_S)
    quit_budget = 2 * DedicatedServer.DEFAULT_QUIT_TIMEOUT_S + DedicatedServer.QUIT_HELPER_SLACK_S
    hold_timeout_ms = int((duration + recovery_s + n_churn * worker_join_timeout + sample_budget + quit_budget) * 1000)

    out_dir = run_dir or (
        TESTLAB_ROOT / "runs" / f"{time.strftime('%Y%m%d-%H%M%S')}-server-soak"
    )
    out_dir.mkdir(parents=True, exist_ok=True)

    srv = DedicatedServer(out_dir / "server", build_dir=Path(os.environ["EVB_SERVER_BUILD"]) if os.environ.get("EVB_SERVER_BUILD") else None)
    stop_event = threading.Event()
    lock = threading.Lock()
    modes = tuple(m.strip() for m in churn_modes if m.strip()) or ("valid",)
    stats = {
        "cycles_total": 0,
        "cycles_ok": 0,
        "cycles_failed": 0,
        "cycles_by_mode": {m: 0 for m in modes},
        "sample_errors": [],
    }

    def churn_worker(worker_idx: int) -> None:
        step = 0
        while not stop_event.is_set() and time.monotonic() < deadline:
            if srv.proc is None or srv.proc.poll() is not None:
                stop_event.set()
                break
            mode = modes[(worker_idx + step) % len(modes)]
            step += 1
            ok, rc, tail = _run_client_cycle(
                srv.port, srv.password, client_timeout_ms, mode, worker_idx
            )
            with lock:
                stats["cycles_total"] += 1
                stats["cycles_by_mode"][mode] = stats["cycles_by_mode"].get(mode, 0) + 1
                if ok:
                    stats["cycles_ok"] += 1
                else:
                    stats["cycles_failed"] += 1
                    if len(stats["sample_errors"]) < 10:
                        stats["sample_errors"].append({"mode": mode, "returncode": rc, "tail": tail})
            if pause_ms > 0:
                stop_event.wait(pause_ms / 1000.0)

    startup_s = srv.start()
    soak_t0 = time.monotonic()
    deadline = soak_t0 + duration
    alive_during_soak = True
    quit_exit_code: int | None = None
    hold_procs: list[subprocess.Popen] = []
    hold_results: list[dict] = []
    churn_workers_finished = True
    entity_samples = {}
    transport_samples = {}
    allocator_samples = {}
    phase_sample_errors = []
    capture_server_state = sample_entities or sample_allocator

    def sample_phase(phase: str) -> None:
        if sample_entities:
            try:
                entity_samples[phase], transport_samples[phase] = sample_replication_stats(srv)
            except (OSError, subprocess.SubprocessError) as exc:
                phase_sample_errors.append(f"{phase} replication: {exc}")
        if sample_allocator:
            try:
                allocator_samples[phase] = sample_allocator_stats(srv)
            except (OSError, subprocess.SubprocessError, ValueError) as exc:
                phase_sample_errors.append(f"{phase} allocator: {exc}")

    try:
        if capture_server_state:
            sample_phase("baseline")
            soak_t0 = time.monotonic()
            deadline = soak_t0 + duration

        with ResourceMonitor(srv.proc.pid, interval) as mon:
            for _ in range(n_hold):
                hold_procs.append(
                    subprocess.Popen(
                        _client_cmd(srv.port, srv.password, "hold", hold_timeout_ms),
                        stdout=subprocess.PIPE,
                        stderr=subprocess.STDOUT,
                        text=True,
                    )
                )

            threads = [
                threading.Thread(
                    target=churn_worker, args=(i,), name=f"soak-churn-{i}", daemon=True
                )
                for i in range(n_churn)
            ]
            for t in threads:
                t.start()

            workload_sample_due = capture_server_state
            while time.monotonic() < deadline:
                if workload_sample_due and time.monotonic() >= soak_t0 + duration / 2:
                    sample_phase("workload")
                    workload_sample_due = False
                if srv.proc.poll() is not None:
                    alive_during_soak = False
                    stop_event.set()
                    break
                time.sleep(min(0.5, max(0.05, deadline - time.monotonic())))

            stop_event.set()
            for t in threads:
                t.join(timeout=worker_join_timeout)
            churn_workers_finished = all(not t.is_alive() for t in threads)
            actual_duration_s = round(time.monotonic() - soak_t0, 3)

            if recovery_s > 0 and churn_workers_finished and srv.proc.poll() is None:
                mon.phase = "after_churn"
                recovery_deadline = time.monotonic() + recovery_s
                while srv.proc.poll() is None and time.monotonic() < recovery_deadline:
                    time.sleep(min(0.5, max(0.0, recovery_deadline - time.monotonic())))

            if capture_server_state and churn_workers_finished and srv.proc.poll() is None:
                sample_phase("after_churn")

        alive_after_soak = srv.proc.poll() is None
        if alive_after_soak:
            quit_exit_code = srv.quit_graceful()
        else:
            alive_during_soak = False
            quit_exit_code = srv.proc.returncode

        for p in hold_procs:
            forced_exit = False
            try:
                out, _ = p.communicate(timeout=15)
            except subprocess.TimeoutExpired:
                forced_exit = True
                p.kill()
                out, _ = p.communicate(timeout=5)
            m = re.search(r"ServerShutdownNotice grace_ms=(\d+)", out or "")
            hold_results.append(
                {
                    "returncode": p.returncode,
                    "shutdown_grace_ms": int(m.group(1)) if m else None,
                    "forced_exit": forced_exit,
                }
            )
    finally:
        for p in hold_procs:
            if p.poll() is None:
                p.kill()
        srv.stop()

    log_text = srv.log_text()
    parse_errors = log_text.count("Couldn't parse")
    samples = mon.samples
    mon_summary = mon.summary()
    after_churn = mon.summary("after_churn")

    rss_start_mib = round(samples[0]["rss"] / MIB, 3) if samples else None
    rss_end_mib = round(samples[-1]["rss"] / MIB, 3) if samples else None
    rss_max_mib = round(max(s["rss"] for s in samples) / MIB, 3) if samples else None
    rss_growth_mib = (
        round(rss_max_mib - rss_start_mib, 3)
        if rss_start_mib is not None and rss_max_mib is not None
        else None
    )
    rss_net_growth_mib = (
        round(rss_end_mib - rss_start_mib, 3)
        if rss_start_mib is not None and rss_end_mib is not None
        else None
    )
    private_start_mib = (
        round(samples[0]["private"] / MIB, 3)
        if samples and samples[0].get("private") is not None
        else None
    )
    private_end_mib = (
        round(samples[-1]["private"] / MIB, 3)
        if samples and samples[-1].get("private") is not None
        else None
    )
    private_max_mib = (
        round(mon_summary["private_max"] / MIB, 3)
        if mon_summary.get("private_max") is not None
        else None
    )
    private_growth_mib = (
        round(private_max_mib - private_start_mib, 3)
        if private_start_mib is not None and private_max_mib is not None
        else None
    )
    threads_max = max((s["threads"] for s in samples), default=None)
    handle_vals = [s["handles"] for s in samples if s.get("handles") is not None]
    handles_start = handle_vals[0] if handle_vals else None
    handles_end = handle_vals[-1] if handle_vals else None
    handles_max = max(handle_vals) if handle_vals else None
    handles_growth = (
        handles_max - handles_start
        if handles_start is not None and handles_max is not None
        else None
    )

    shutdown_notices_ok = sum(
        1 for h in hold_results if h["shutdown_grace_ms"] == 500 and h["returncode"] == 0
    )

    failures: list[str] = list(phase_sample_errors)
    if sample_entities and len(entity_samples) != 3:
        failures.append("expected baseline, workload and after-churn entity samples")
    if not churn_workers_finished:
        failures.append("churn workers did not terminate before shutdown")
    if recovery_s > 0 and after_churn["n"] < 2:
        failures.append("insufficient resource samples after churn")
    if not alive_during_soak:
        failures.append(f"server died during soak (exit_code={quit_exit_code})")
    if quit_exit_code != 0:
        failures.append(f"graceful /quit returned {quit_exit_code}, expected 0")
    if parse_errors > 0:
        failures.append(f"found {parse_errors} 'Couldn't parse' lines in server log")
    if len(samples) < 2 or rss_growth_mib is None:
        failures.append(f"insufficient ResourceMonitor samples (n={len(samples)})")
    else:
        if rss_growth_mib > max_rss_growth_mib:
            failures.append(
                f"RSS growth {rss_growth_mib:.3f} MiB exceeded limit {max_rss_growth_mib:.3f} MiB"
            )
        if threads_max is not None and threads_max > max_threads:
            failures.append(
                f"threads_max {threads_max} exceeded limit {max_threads}"
            )
        if handles_growth is not None and handles_growth > max_handles_growth:
            failures.append(
                f"handles_growth {handles_growth} exceeded limit {max_handles_growth}"
            )
    if n_churn > 0:
        if stats["cycles_ok"] == 0:
            failures.append("no successful churn client connect/disconnect cycles")
        if stats["cycles_failed"] > 0:
            failures.append(
                f"{stats['cycles_failed']}/{stats['cycles_total']} churn cycles failed"
            )
    if n_hold > 0 and shutdown_notices_ok != n_hold:
        failures.append(
            f"only {shutdown_notices_ok}/{n_hold} hold clients received ServerShutdownNotice grace_ms=500 and exited cleanly"
        )

    passed = len(failures) == 0
    result = {
        "status": "PASS" if passed else "FAIL",
        "params": {
            "clients": clients,
            "hold_clients": n_hold,
            "churn_clients": n_churn,
            "duration_s": duration,
            "recovery_s": recovery_s,
            "interval_s": interval,
            "max_rss_growth_mib": max_rss_growth_mib,
            "max_threads": max_threads,
            "max_handles_growth": max_handles_growth,
            "client_timeout_ms": client_timeout_ms,
            "hold_timeout_ms": hold_timeout_ms,
            "pause_ms": pause_ms,
            "churn_modes": list(modes),
        },
        "server": {
            "run_dir": str(out_dir),
            "port": srv.port,
            "startup_s": round(startup_s, 3),
            "alive_during_soak": alive_during_soak,
            "quit_exit_code": quit_exit_code,
            "parse_errors": parse_errors,
        },
        "hold_clients": {
            "total": n_hold,
            "shutdown_notices_grace_500": shutdown_notices_ok,
            "details": hold_results,
        },
        "cycles": {
            "total": stats["cycles_total"],
            "ok": stats["cycles_ok"],
            "failed": stats["cycles_failed"],
            "by_mode": stats["cycles_by_mode"],
            "sample_errors": stats["sample_errors"],
        },
        "resources": {
            "samples_n": len(samples),
            "window_s": round(mon_summary.get("window_s", 0.0), 3),
            "cpu_core_pct": mon_summary.get("cpu_core_pct"),
            "rss_start_mib": rss_start_mib,
            "rss_max_mib": rss_max_mib,
            "rss_end_mib": rss_end_mib,
            "rss_growth_mib": rss_growth_mib,
            "rss_net_growth_mib": rss_net_growth_mib,
            "private_start_mib": private_start_mib,
            "private_max_mib": private_max_mib,
            "private_end_mib": private_end_mib,
            "private_growth_mib": private_growth_mib,
            "threads_max": threads_max,
            "handles_start": handles_start,
            "handles_max": handles_max,
            "handles_end": handles_end,
            "handles_growth": handles_growth,
            "actual_duration_s": actual_duration_s,
            "after_churn": after_churn,
            "entities": entity_samples,
            "transport_peers": transport_samples,
            "allocator_default_heap": allocator_samples,
        },
        "failures": failures,
    }

    out_json = out_dir / "soak_result.json"
    out_json.write_text(
        json.dumps({**result, "samples": samples}, indent=2), encoding="utf-8"
    )
    return result


def main() -> int:
    ap = argparse.ArgumentParser(
        description="Loopback dedicated-server soak test with steady hold + churn clients."
    )
    ap.add_argument(
        "--clients",
        type=int,
        default=4,
        help="Total simultaneous clients (split into hold + churn; default: 4).",
    )
    ap.add_argument(
        "--hold-clients",
        type=int,
        default=None,
        help="Number of steady hold clients (default: max(1, clients // 2)).",
    )
    ap.add_argument(
        "--duration",
        type=float,
        default=60.0,
        help="Soak duration in seconds (default: 60).",
    )
    ap.add_argument(
        "--recovery",
        type=float,
        default=0.0,
        help="Seconds to sample after churn workers finish, with hold clients still connected.",
    )
    ap.add_argument(
        "--entity-samples",
        action="store_true",
        help="Record server entity counts and per-peer transport status at baseline, mid-workload and after churn.",
    )
    ap.add_argument(
        "--allocator-samples",
        action="store_true",
        help="Sample the server update thread's default mimalloc heap at baseline, mid-workload and after churn.",
    )
    ap.add_argument(
        "--interval",
        type=float,
        default=1.0,
        help="ResourceMonitor sampling interval in seconds (default: 1.0).",
    )
    ap.add_argument(
        "--max-rss-growth-mib",
        type=float,
        default=64.0,
        help="Fail if peak RSS minus initial RSS exceeds this MiB threshold (default: 64.0).",
    )
    ap.add_argument(
        "--max-threads",
        type=int,
        default=64,
        help="Fail if server thread count exceeds this threshold (default: 64).",
    )
    ap.add_argument(
        "--max-handles-growth",
        type=int,
        default=256,
        help="Fail if Windows handle count growth exceeds this threshold (default: 256).",
    )
    ap.add_argument(
        "--churn-modes",
        type=str,
        default="valid",
        help="Comma-separated headless modes cycled by churn workers (default: valid).",
    )
    ap.add_argument(
        "--client-timeout-ms",
        type=int,
        default=5000,
        help="Per-churn-client timeout in ms (default: 5000).",
    )
    ap.add_argument(
        "--pause-ms",
        type=int,
        default=50,
        help="Pause between reconnect cycles per churn worker in ms (default: 50).",
    )
    ap.add_argument(
        "--out",
        type=Path,
        default=None,
        help="Run output directory (default: testlab/runs/<timestamp>-server-soak).",
    )
    args = ap.parse_args()

    try:
        result = run_soak(
            clients=args.clients,
            hold_clients=args.hold_clients,
            duration=args.duration,
            interval=args.interval,
            max_rss_growth_mib=args.max_rss_growth_mib,
            max_threads=args.max_threads,
            max_handles_growth=args.max_handles_growth,
            client_timeout_ms=args.client_timeout_ms,
            pause_ms=args.pause_ms,
            churn_modes=tuple(args.churn_modes.split(",")),
            run_dir=args.out,
            recovery_s=args.recovery,
            sample_entities=args.entity_samples,
            sample_allocator=args.allocator_samples,
        )
    except FileNotFoundError as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2

    print(json.dumps(result, indent=2))
    return 0 if result["status"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(main())
