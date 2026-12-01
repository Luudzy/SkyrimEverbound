"""Verify that the binaries of a candidate come from ONE build before packaging.

The embedded BUILD_COMMIT (generated header) is NOT reliable evidence of the source commit: xmake regenerates the header
only on some reconfigures and does not recompile every unit that includes it (round 0.2 and the BUILD_COMMIT experiment).
This script therefore checks (1) every given binary embeds the same single version string, so client, server and headless
agree for the handshake, and (2) prints the SHA-256 of each file for the manifest. It does not prove the commit.

Usage: verify_build_identity.py FILE [FILE ...]   (exit 0 = consistent, 1 = mixed or missing version strings)
"""
import hashlib
import re
import sys
from pathlib import Path

PATTERN = re.compile(rb"v\d+\.\d+\.\d+-\d+-g[0-9a-f]{7,40}")


def versions_in(data: bytes) -> set[str]:
    return {m.decode() for m in PATTERN.findall(data)}


def check(paths: list[Path]) -> tuple[bool, dict]:
    report = {}
    seen: set[str] = set()
    ok = True
    for path in paths:
        data = path.read_bytes()
        found = versions_in(data)
        report[path.name] = {"sha256": hashlib.sha256(data).hexdigest(), "versions": sorted(found)}
        if len(found) != 1:
            ok = False
        seen |= found
    if len(seen) != 1:
        ok = False
    return ok, report


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print(__doc__)
        return 2
    ok, report = check([Path(a) for a in argv[1:]])
    for name, info in report.items():
        print(f"{name}: {', '.join(info['versions']) or 'NO VERSION STRING'}  sha256={info['sha256']}")
    print("CONSISTENT" if ok else "MIXED OR MISSING: do not package")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
