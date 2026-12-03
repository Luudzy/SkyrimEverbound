"""Read-only, bounded Git context index. Never fetch or modify a worktree."""
import argparse
import subprocess
from pathlib import Path


def git(repo, *args):
    result = subprocess.run(["git", "--no-optional-locks", "-C", str(repo), *args], capture_output=True, text=True, encoding="utf-8", errors="replace")
    if result.returncode:
        raise SystemExit(f"git {args[0]} failed ({result.returncode}): {result.stderr[:500]}")
    return result.stdout.strip()


def bounded(label, value, cap=20):
    lines = value.splitlines()
    print(f"{label}: {len(lines)} line(s)")
    for line in lines[:cap]:
        print(line[:300])
    if len(lines) > cap:
        print(f"... {len(lines)-cap} omitted; inspect targeted paths with git.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--repo", default=".", type=Path)
    p.add_argument("--base", help="Known checkpoint SHA or ref")
    a = p.parse_args()
    print("HEAD:", git(a.repo, "rev-parse", "HEAD"))
    print("Branch:", git(a.repo, "rev-parse", "--abbrev-ref", "HEAD"))
    bounded("Worktree", git(a.repo, "status", "--short", "--untracked-files=normal"))
    bounded("Recent commits", git(a.repo, "log", "-6", "--format=%h %s"), 6)
    if a.base:
        base = git(a.repo, "rev-parse", "--verify", "--end-of-options", a.base+"^{commit}")
        bounded("Changed paths since checkpoint", git(a.repo, "diff", "--name-status", base, "HEAD", "--"))


if __name__ == "__main__":
    main()
