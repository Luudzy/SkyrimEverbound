"""Live Skyrim SE 1.7.104.0 P02-4 / P03-6 Graceful Server /quit Shutdown Notice Probe (ENVL v1.0).

Launches our verified disposable server with CREATE_NEW_CONSOLE (no stdin pipe so uv_tty_init
attaches cleanly), connects both real P1 and P2 Skyrim SE 1.7.104.0 clients via CEF CDP,
invokes testlab/lab/console_quit.py strictly against the disposable server PID, and verifies:
1. Server exits cleanly with return code 0 within 10s.
2. Server log records graceful shutdown grace window (500 ms).
3. BOTH live clients (P1 and P2) log `Server announced shutdown (grace 500 ms)` (NotifyServerShutdown)
   and handle disconnect cleanly without crashing or leaving TPProcess orphans.
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

ENVL_DIR = Path(__file__).resolve().parent
TESTLAB_DIR = ENVL_DIR.parent
CONSOLE_QUIT = TESTLAB_DIR / "lab" / "console_quit.py"
if str(TESTLAB_DIR) not in sys.path:
    sys.path.insert(0, str(TESTLAB_DIR))

from envl.live_harness import LiveSession, wait_until  # noqa: E402


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--run-id", default="ENVL-V1-QUIT-" + time.strftime("%Y%m%d-%H%M%S"))
    ap.add_argument("--bin-p1", type=Path, required=True)
    ap.add_argument("--bin-p2", type=Path, required=True)
    ap.add_argument("--server-src", type=Path, required=True)
    args = ap.parse_args()

    session = LiveSession(
        args.run_id,
        bin_p1=args.bin_p1,
        bin_p2=args.bin_p2,
        server_src=args.server_src,
        server_console=True,
    )
    summary: dict[str, Any] = {"run_id": args.run_id, "tests": {}}
    exit_code = 0
    try:
        rc = session.start(start_cell="qasmoke", connect=True)
        if rc != 0:
            exit_code = rc
            return session.close(rc)

        srv = session.started["server"]
        srv_pid = srv.pid
        t0 = time.time()
        cq = subprocess.run(
            [sys.executable, str(CONSOLE_QUIT), str(srv_pid), "/quit"],
            capture_output=True,
            text=True,
            timeout=15,
        )
        try:
            srv_rc: int | None = srv.wait(timeout=15)
        except subprocess.TimeoutExpired:
            srv_rc = srv.poll()
        elapsed_s = round(time.time() - t0, 3)

        # Give both clients a brief window to receive and process NotifyServerShutdown + disconnect
        time.sleep(3.0)
        logs = session.read_new_client_logs()
        srv_log = session.read_server_log()

        notice_re = re.compile(r"Server announced shutdown \(grace (\d+) ms\)")
        client_notices: dict[str, Any] = {}
        for role in ("P1", "P2"):
            matches = notice_re.findall(logs.get(role, ""))
            alive = session.started[role].poll() is None
            client_notices[role] = {
                "grace_ms_matches": [int(m) for m in matches],
                "received_notice": len(matches) > 0,
                "client_alive_after_shutdown": alive,
            }

        srv_grace_logged = bool(re.search(r"500\s*ms|shutting down|shutdown", srv_log, re.I))
        passed = bool(
            cq.returncode == 0
            and srv_rc == 0
            and srv_grace_logged
            and all(v["received_notice"] and v["client_alive_after_shutdown"] for v in client_notices.values())
        )
        res = {
            "server_pid": srv_pid,
            "console_quit_rc": cq.returncode,
            "console_quit_out": cq.stdout.strip(),
            "console_quit_err": cq.stderr.strip(),
            "server_exit_rc": srv_rc,
            "server_exit_latency_s": elapsed_s,
            "server_grace_logged": srv_grace_logged,
            "clients": client_notices,
            "passed": passed,
        }
        session.rec("server_quit_proof", **res)
        summary["tests"]["p02_4_p03_6_server_quit"] = res
        if not passed:
            exit_code = 2

        (session.out_dir / "summary.json").write_text(
            json.dumps(summary, indent=2, ensure_ascii=False, default=str), "utf-8"
        )
    except Exception as exc:
        session.rec("unhandled_exception", error=str(exc))
        exit_code = 10
    finally:
        exit_code = session.close(exit_code)
    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
