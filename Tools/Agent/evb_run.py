"""Run an explicitly supplied noninteractive command; keep full output in a local temp file."""
import subprocess
import sys
import tempfile
import time
from pathlib import Path


def main():
    if len(sys.argv) < 3 or sys.argv[1] != "--":
        print("Usage: python evb_run.py -- command [args...]", file=sys.stderr)
        return 2
    # Do not echo command arguments (they may contain sensitive data).
    path = None
    start = time.monotonic()
    try:
        with tempfile.NamedTemporaryFile(prefix="evb-run-", suffix=".log", delete=False) as log:
            path = Path(log.name)
            result = subprocess.run(sys.argv[2:], stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, shell=False)
        code = result.returncode
    except OSError as exc:
        print(f"Could not execute command: {type(exc).__name__}", file=sys.stderr)
        code = 127
    except KeyboardInterrupt:
        code = 130
    print(f"exit={code} elapsed={time.monotonic()-start:.2f}s")
    if path:
        print(f"local_log={path} bytes={path.stat().st_size}")
    print("Inspect relevant log sections to verify assertions and skips; exit zero alone is not certification.")
    return code if code >= 0 else 128 - code


if __name__ == "__main__":
    sys.exit(main())
