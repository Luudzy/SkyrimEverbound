"""Reusable ENVL two-client live Skyrim SE 1.7.104.0 harness.

Preserves all Phase I safety invariants:
- Never touches personal saves or INIs (saves_guard backup + verify; runtime-only setAlwaysActive).
- Backs up and restores HKCU\\Software\\TiltedPhoques\\TiltedEvolution\\Skyrim Special Edition.
- Refuses to start if unrelated Skyrim processes or required ports are already active.
- Stops ONLY processes spawned by this harness (plus direct child TPProcess.exe orphans of our PIDs).
- Verifies binary identity (verify_build_identity.py) before launching.
- Enforces Protagonist Mode (bProtagonistMode=true) on the isolated dedicated server.
"""
from __future__ import annotations

import base64
import datetime
import hashlib
import http.client
import json
import math
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import time
from pathlib import Path, PureWindowsPath
from typing import Any, Callable
from urllib.parse import urlparse

ENVL_DIR = Path(__file__).resolve().parent
TESTLAB_DIR = ENVL_DIR.parent
if str(TESTLAB_DIR) not in sys.path:
    sys.path.insert(0, str(TESTLAB_DIR))

from envl.devbench import DevBenchClient  # noqa: E402
from envl.provision import _assert_safe_write_target  # noqa: E402

DEFAULT_ENVL_ROOT = Path(r"D:/tmp/evb-envl")
SAVES_GUARD = TESTLAB_DIR / "scripts" / "saves_guard.py"
VERIFY_BUILD_IDENTITY = TESTLAB_DIR / "scripts" / "verify_build_identity.py"
HKCU_KEY = r"HKCU\Software\TiltedPhoques\TiltedEvolution\Skyrim Special Edition"


def now_iso() -> str:
    return datetime.datetime.now().isoformat(timespec="milliseconds")


def port_busy(port: int, udp: bool = False) -> bool:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM if udp else socket.SOCK_STREAM)
    try:
        sock.bind(("127.0.0.1", port))
        return False
    except OSError:
        return True
    finally:
        sock.close()


def tasklist_csv() -> str:
    return subprocess.run(
        ["tasklist", "/FO", "CSV", "/NH"], capture_output=True, text=True, errors="replace"
    ).stdout


def wait_until(pred: Callable[[], Any], timeout_s: float, interval_s: float = 1.0) -> Any:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        val = pred()
        if val:
            return val
        time.sleep(interval_s)
    return None


def cdp_list_targets(host: str, port: int = 8384, timeout_s: float = 3.0) -> list[dict[str, Any]]:
    """Query CEF DevTools /json over IPv4 ('127.0.0.1') or IPv6 ('::1')."""
    try:
        conn = http.client.HTTPConnection(host, port, timeout=timeout_s)
        conn.request("GET", "/json")
        resp = conn.getresponse()
        raw = resp.read()
        conn.close()
        if resp.status != 200:
            return []
        data = json.loads(raw.decode("utf-8", "replace"))
        return data if isinstance(data, list) else []
    except Exception:
        return []


def cdp_eval(ws_url: str, expression: str, *, connect_host: str | None = None, timeout_s: float = 5.0) -> dict[str, Any]:
    """Minimal stdlib RFC-6455 WebSocket client for CEF CDP Runtime.evaluate."""
    parsed = urlparse(ws_url)
    host = connect_host or parsed.hostname or "127.0.0.1"
    port = parsed.port or 8384
    path = parsed.path or "/"
    if parsed.query:
        path += "?" + parsed.query
    af = socket.AF_INET6 if ":" in host else socket.AF_INET
    sock = socket.socket(af, socket.SOCK_STREAM)
    sock.settimeout(timeout_s)
    try:
        sock.connect((host, port))
        key = base64.b64encode(os.urandom(16)).decode("ascii")
        host_hdr = f"[{host}]:{port}" if ":" in host else f"{host}:{port}"
        req = (
            f"GET {path} HTTP/1.1\r\n"
            f"Host: {host_hdr}\r\n"
            "Upgrade: websocket\r\n"
            "Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            "Sec-WebSocket-Version: 13\r\n\r\n"
        )
        sock.sendall(req.encode("ascii"))
        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = sock.recv(4096)
            if not chunk:
                raise RuntimeError("CDP handshake EOF")
            buf += chunk
        header, rest = buf.split(b"\r\n\r\n", 1)
        if b" 101 " not in header.split(b"\r\n", 1)[0]:
            raise RuntimeError(f"CDP upgrade failed: {header[:120]!r}")

        payload = json.dumps(
            {
                "id": 1,
                "method": "Runtime.evaluate",
                "params": {"expression": expression, "returnByValue": True},
            }
        ).encode("utf-8")
        mask = os.urandom(4)
        masked = bytes(b ^ mask[i & 3] for i, b in enumerate(payload))
        n = len(payload)
        if n < 126:
            frame = bytes([0x81, 0x80 | n]) + mask + masked
        elif n < 65536:
            frame = bytes([0x81, 0xFE]) + struct.pack("!H", n) + mask + masked
        else:
            frame = bytes([0x81, 0xFF]) + struct.pack("!Q", n) + mask + masked
        sock.sendall(frame)

        def read_exact(k: int) -> bytes:
            nonlocal rest
            while len(rest) < k:
                chunk = sock.recv(4096)
                if not chunk:
                    raise RuntimeError("CDP frame EOF")
                rest += chunk
            out, rest = rest[:k], rest[k:]
            return out

        deadline = time.time() + timeout_s
        while time.time() < deadline:
            b1, b2 = read_exact(2)
            opcode = b1 & 0x0F
            length = b2 & 0x7F
            if length == 126:
                length = struct.unpack("!H", read_exact(2))[0]
            elif length == 127:
                length = struct.unpack("!Q", read_exact(8))[0]
            body = read_exact(length)
            if opcode == 0x01:
                msg = json.loads(body.decode("utf-8", "replace"))
                if msg.get("id") == 1:
                    return {"ok": True, "response": msg}
        return {"ok": False, "error": "timeout waiting for CDP reply"}
    except Exception as exc:
        return {"ok": False, "error": str(exc)}
    finally:
        sock.close()


def inspect_cdp_listeners(port: int = 8384) -> list[dict[str, Any]]:
    ps = (
        f"Get-NetTCPConnection -LocalPort {port} -State Listen -ErrorAction SilentlyContinue | "
        "Select-Object LocalAddress, LocalPort, OwningProcess | ConvertTo-Json -Compress"
    )
    out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True).stdout.strip()
    if not out:
        return []
    try:
        parsed = json.loads(out)
        return parsed if isinstance(parsed, list) else [parsed]
    except Exception:
        return []


def vec_dist(a: list[float] | None, b: list[float] | None) -> float | None:
    if not a or not b or len(a) < 3 or len(b) < 3:
        return None
    if not all(math.isfinite(float(x)) for x in list(a[:3]) + list(b[:3])):
        return None
    return round(math.sqrt(sum((float(x) - float(y)) ** 2 for x, y in zip(a[:3], b[:3]))), 3)


def extract_pos_from_node(node: dict[str, Any]) -> list[float] | None:
    for key in ("worldPosition", "worldPos", "world", "position", "pos"):
        val = node.get(key)
        if isinstance(val, list) and len(val) >= 3:
            return [float(val[0]), float(val[1]), float(val[2])]
        if isinstance(val, dict):
            if "translate" in val and isinstance(val["translate"], list) and len(val["translate"]) >= 3:
                return [float(val["translate"][0]), float(val["translate"][1]), float(val["translate"][2])]
            if all(k in val for k in ("x", "y", "z")):
                return [float(val["x"]), float(val["y"]), float(val["z"])]
    return None


def find_key_nodes(nodes_data: dict[str, Any]) -> dict[str, Any]:
    """Extract Root, Pelvis, Spine, Head, and top-level node world positions from inspect(kind='nodes')."""
    nodes = nodes_data.get("nodes") or nodes_data.get("items") or []
    found: dict[str, Any] = {"total_nodes": len(nodes)}
    if nodes and isinstance(nodes[0], dict):
        found["first_node_sample_keys"] = sorted(nodes[0].keys())
        found["root_0"] = {
            "name": nodes[0].get("name"),
            "pos": extract_pos_from_node(nodes[0]),
        }
    patterns = {
        "npc_root": re.compile(r"NPC\s*Root|^Root$", re.I),
        "pelvis": re.compile(r"Pelvis|Pelv", re.I),
        "com": re.compile(r"NPC\s*COM|\bCOM\b", re.I),
        "spine": re.compile(r"Spine1|Spine\b", re.I),
        "head": re.compile(r"NPC\s*Head|\bHead\b", re.I),
    }
    for n in nodes:
        if not isinstance(n, dict):
            continue
        name = str(n.get("name", ""))
        for slot, pat in patterns.items():
            if slot not in found and pat.search(name):
                found[slot] = {
                    "name": name,
                    "pos": extract_pos_from_node(n),
                    "culled": n.get("culled"),
                }
    return found


def _reserve_run_directory(envl_root: Path, out_root: Path | None, run_id: str) -> Path:
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,119}", run_id) or run_id.endswith(".") or PureWindowsPath(run_id).is_reserved():
        raise ValueError(f"Invalid ENVL run-id: {run_id!r}")

    root = envl_root.absolute()
    if root.resolve(strict=True) != root:
        raise ValueError(f"ENVL root must not traverse a symlink or junction: {root}")

    out_dir = ((out_root or (root / "v1-runs")).absolute()) / run_id
    _assert_safe_write_target(out_dir, root)
    out_dir.mkdir(parents=True, exist_ok=False)
    return out_dir


class LiveSession:
    def __init__(
        self,
        run_id: str,
        *,
        envl_root: Path = DEFAULT_ENVL_ROOT,
        bin_p1: Path | None = None,
        bin_p2: Path | None = None,
        server_src: Path | None = None,
        out_root: Path | None = None,
        server_port: int = 10578,
        p1_env: dict[str, str] | None = None,
        p2_env: dict[str, str] | None = None,
        extra_ini: dict[str, str] | None = None,
        server_console: bool = False,
    ) -> None:
        self.run_id = run_id
        self.envl_root = envl_root.absolute()
        self.server_port = server_port
        self.extra_ini = dict(extra_ini or {})
        self.server_console = bool(server_console)
        self.server_src = server_src or (self.envl_root / "server-v1")
        self.out_dir = _reserve_run_directory(self.envl_root, out_root, run_id)
        self.evidence_path = self.out_dir / "evidence.jsonl"

        self.clients: dict[str, dict[str, Any]] = {
            "P1": {
                "bin": bin_p1 or (envl_root / "bin-v1-p1"),
                "inst": envl_root / "inst-p1",
                "port": 8920,
                "env": dict(p1_env or {}),
            },
            "P2": {
                "bin": bin_p2 or (envl_root / "bin-v1-p2"),
                "inst": envl_root / "inst-p2",
                "port": 8921,
                "env": dict(p2_env or {}),
            },
        }
        self.db: dict[str, DevBenchClient] = {
            role: DevBenchClient(port=cfg["port"], timeout_s=8.0) for role, cfg in self.clients.items()
        }
        self.started: dict[str, subprocess.Popen[Any]] = {}
        self.srv_dir = self.out_dir / "server"
        self.srv_log_fh: Any = None
        self.reg_backup = self.out_dir / "hkcu-before.reg"
        self._reg_backup_sha256: str | None = None
        self.saves_backup: str | None = None
        self.log_offsets: dict[str, int] = {}
        self._closed: bool = False
        self.cdp: dict[str, dict[str, Any]] = {}
        self.client_conn_ids: dict[str, str] = {}

    def verify_instance_isolation(self) -> tuple[bool, dict[str, Any]]:
        """G10 fail-closed containment check: verify bin/inst/logs/INIs resolve strictly inside envl_root."""
        envl_real = self.envl_root.resolve(strict=True)
        user_docs = (Path(os.environ.get("USERPROFILE", "")) / "Documents" / "My Games" / "Skyrim Special Edition").resolve()
        details: dict[str, Any] = {"envl_root": str(envl_real), "personal_docs": str(user_docs), "checks": {}}
        ok = True

        def is_reparse_or_symlink(path: Path) -> bool:
            try:
                if path.is_symlink():
                    return True
                st = os.lstat(path)
                attrs = getattr(st, "st_file_attributes", 0)
                return bool(attrs & 0x0400)
            except OSError:
                return False

        def has_reparse_in_chain(base: Path, target: Path) -> bool:
            """Walk every path segment from base (inclusive) down to target checking for symlinks/junctions."""
            if is_reparse_or_symlink(base):
                return True
            try:
                rel = target.relative_to(base)
            except ValueError:
                return is_reparse_or_symlink(target)
            cur = base
            for part in rel.parts:
                cur = cur / part
                if is_reparse_or_symlink(cur):
                    return True
            return False

        def check_inside(
            label: str,
            path: Path,
            *,
            must_exist: bool = True,
            allow_reparse: bool = False,
            contained_in: Path | None = None,
        ) -> Path | None:
            nonlocal ok
            try:
                base_root = contained_in if contained_in is not None else self.envl_root
                base_real = base_root.resolve(strict=True)
                reparse = has_reparse_in_chain(base_root, path)
                resolved = path.resolve(strict=must_exist)
                inside_envl = resolved.is_relative_to(envl_real)
                inside_base = resolved.is_relative_to(base_real)
                touches_personal = resolved == user_docs or resolved.is_relative_to(user_docs)
                item_ok = inside_envl and inside_base and not touches_personal and (allow_reparse or not reparse)
                details["checks"][label] = {
                    "raw": str(path),
                    "resolved": str(resolved),
                    "reparse": reparse,
                    "inside_envl": inside_envl,
                    "inside_base": inside_base,
                    "touches_personal": touches_personal,
                    "ok": item_ok,
                }
                if not item_ok:
                    ok = False
                return resolved
            except Exception as exc:
                details["checks"][label] = {"raw": str(path), "error": str(exc), "ok": False}
                ok = False
                return None

        check_inside("server_src", self.server_src)
        check_inside("out_dir", self.out_dir)
        resolved_bins: dict[str, Path | None] = {}
        resolved_insts: dict[str, Path | None] = {}
        for role, cfg in self.clients.items():
            resolved_bins[role] = check_inside(f"{role}_bin", cfg["bin"])
            resolved_insts[role] = check_inside(f"{role}_inst", cfg["inst"])
            check_inside(f"{role}_launcher", cfg["bin"] / "SkyrimTogether.exe", contained_in=cfg["bin"])
            check_inside(f"{role}_data", cfg["inst"] / "Data", contained_in=cfg["inst"])
            db_cfg = cfg["inst"] / "Data" / "SKSE" / "Plugins" / "devbench" / "config.json"
            check_inside(f"{role}_devbench_config", db_cfg, contained_in=cfg["inst"])
            if db_cfg.is_file():
                try:
                    parsed_port = json.loads(db_cfg.read_text("utf-8")).get("port")
                    port_ok = parsed_port == cfg["port"]
                    details["checks"][f"{role}_devbench_port"] = {
                        "expected": cfg["port"],
                        "actual": parsed_port,
                        "ok": port_ok,
                    }
                    if not port_ok:
                        ok = False
                except Exception as exc:
                    details["checks"][f"{role}_devbench_port"] = {"error": str(exc), "ok": False}
                    ok = False
            if (cfg["bin"] / "logs").exists():
                check_inside(f"{role}_logs", cfg["bin"] / "logs", contained_in=cfg["bin"])
            if (cfg["inst"] / "Skyrim_Default.ini").exists():
                check_inside(f"{role}_default_ini", cfg["inst"] / "Skyrim_Default.ini", contained_in=cfg["inst"])
            if (cfg["inst"] / "Saves").exists():
                check_inside(f"{role}_saves_dir", cfg["inst"] / "Saves", contained_in=cfg["inst"])

        distinct_bins = (
            resolved_bins.get("P1") is not None
            and resolved_bins.get("P2") is not None
            and resolved_bins["P1"] != resolved_bins["P2"]
        )
        distinct_insts = (
            resolved_insts.get("P1") is not None
            and resolved_insts.get("P2") is not None
            and resolved_insts["P1"] != resolved_insts["P2"]
        )
        details["checks"]["distinct_client_roots"] = {
            "distinct_bins": distinct_bins,
            "distinct_insts": distinct_insts,
            "ok": distinct_bins and distinct_insts,
        }
        if not (distinct_bins and distinct_insts):
            ok = False
        return ok, details

    def verify_devbench_pid(self, role: str, stage: str) -> bool:
        """G10 strict PID identity barrier: confirm DevBench port serves our exact spawned client PID."""
        proc = self.started.get(role)
        if not proc or proc.poll() is not None:
            self.rec("devbench_pid_mismatch", role=role, stage=stage, expected=proc.pid if proc else None, actual=None, reason="process_not_running")
            return False
        h = self.db[role].health()
        actual_pid = (h.get("data") or {}).get("pid") if h.get("ok") else None
        if actual_pid != proc.pid:
            self.rec("devbench_pid_mismatch", role=role, stage=stage, expected=proc.pid, actual=actual_pid, health=h)
            return False
        return True

    def rec(self, step: str, **data: Any) -> dict[str, Any]:
        entry = {"run_id": self.run_id, "t": now_iso(), "step": step, **data}
        with self.evidence_path.open("a", encoding="utf-8") as fh:
            fh.write(json.dumps(entry, ensure_ascii=False, default=str) + "\n")
        print(json.dumps(entry, ensure_ascii=False, default=str)[:1400], flush=True)
        return entry

    def _client_log_paths(self, role: str) -> list[Path]:
        return sorted((self.clients[role]["bin"] / "logs").glob("tp_client*.log"))

    def snapshot_log_offsets(self) -> None:
        self.log_offsets = {}
        for role in self.clients:
            for p in self._client_log_paths(role):
                try:
                    p.unlink()
                except OSError:
                    self.log_offsets[str(p)] = p.stat().st_size

    def read_new_client_logs(self) -> dict[str, str]:
        out: dict[str, str] = {}
        for role in self.clients:
            chunks: list[str] = []
            for p in self._client_log_paths(role):
                if not p.is_file():
                    continue
                sz = p.stat().st_size
                start = self.log_offsets.get(str(p), 0)
                if start > sz:
                    start = 0
                with p.open("rb") as fh:
                    fh.seek(start)
                    txt = fh.read().decode("utf-8", "replace")
                if txt:
                    chunks.append(txt)
            out[role] = "\n".join(chunks)
        return out

    def read_server_log(self) -> str:
        logs_dir = self.srv_dir / "logs"
        if not logs_dir.is_dir():
            return ""
        return "".join(lp.read_text("utf-8", "replace") for lp in sorted(logs_dir.glob("*.log")))

    def connection_ids(self) -> list[str]:
        return sorted(set(re.findall(r"New player '[^']*' \[(\w+)\] connected", self.read_server_log())))

    def focus(self, role: str) -> tuple[bool, list[dict[str, Any]]]:
        attempts: list[dict[str, Any]] = []
        for method in ("devbench", "alt_appactivate", "devbench"):
            if method == "devbench":
                r = self.db[role].call_tool(
                    "input", {"device": "mouse", "action": "move", "x": 40, "y": 40, "focusWindow": True}
                )
                attempts.append({"method": method, "ok": r.get("ok"), "status": r.get("status")})
            else:
                ps = (
                    "Add-Type -Namespace W -Name K -MemberDefinition "
                    "'[DllImport(\"user32.dll\")] public static extern void keybd_event(byte b, byte s, uint f, System.UIntPtr e);';"
                    "[W.K]::keybd_event(0x12,0,0,[UIntPtr]::Zero); [W.K]::keybd_event(0x12,0,2,[UIntPtr]::Zero);"
                    f"(New-Object -ComObject WScript.Shell).AppActivate({self.started[role].pid})"
                )
                subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True)
                attempts.append({"method": method})
            time.sleep(1.5)
            st = self.db[role].inspect_state().get("data", {})
            if st.get("windowFocused"):
                return True, attempts
        return False, attempts

    def discover_cdp(self) -> dict[str, dict[str, Any]]:
        """Map P1 and P2 to their own CEF CDP endpoints, requiring BOTH OwningProcess == spawned PID AND bin_name URL match."""
        listeners = inspect_cdp_listeners(8384)
        self.rec("cdp_listeners", listeners=listeners)
        pid_by_host: dict[str, int] = {}
        for li in listeners:
            addr = str(li.get("LocalAddress", ""))
            pid = li.get("OwningProcess")
            if addr in ("127.0.0.1", "::1") and isinstance(pid, int):
                pid_by_host[addr] = pid

        mapped: dict[str, dict[str, Any]] = {}
        for host in ("127.0.0.1", "::1"):
            owner_pid = pid_by_host.get(host)
            if owner_pid is None:
                continue
            targets = cdp_list_targets(host, 8384)
            for t in targets:
                url = str(t.get("url", ""))
                ws = str(t.get("webSocketDebuggerUrl", ""))
                if not ws:
                    continue
                for role, cfg in self.clients.items():
                    proc = self.started.get(role)
                    bin_name = cfg["bin"].name.lower()
                    if proc and owner_pid == proc.pid and bin_name in url.lower() and role not in mapped:
                        mapped[role] = {"host": host, "pid": owner_pid, "url": url, "ws": ws}
        self.cdp = mapped
        self.rec("cdp_discovered", mapped=mapped)
        return mapped

    def eval_ui(self, role: str, expression: str) -> dict[str, Any]:
        info = self.cdp.get(role)
        if not info:
            self.discover_cdp()
            info = self.cdp.get(role)
        if not info:
            return {"ok": False, "error": f"No CDP endpoint discovered for {role}"}
        return cdp_eval(info["ws"], expression, connect_host=info["host"])

    def connect_client(self, role: str, expected_count: int) -> bool:
        """Connect a single client independently via CEF CDP skyrimtogether.connect (strict PID-verified endpoint)."""
        if not self.verify_devbench_pid(role, "pre_cdp_connect"):
            return False
        before_ids = set(self.connection_ids())
        expr = f"skyrimtogether.connect('127.0.0.1', {self.server_port}, ''); 'sent'"
        for attempt in range(2):
            res = self.eval_ui(role, expr)
            ids = wait_until(lambda: (lambda c: c if len(c) >= expected_count else None)(self.connection_ids()), 15.0, 0.5)
            new_ids = sorted(set(ids or []) - before_ids)
            if new_ids:
                self.client_conn_ids[role] = new_ids[-1]
            self.rec("cdp_connect", role=role, attempt=attempt + 1, res=res, ids=ids, assigned_conn_id=self.client_conn_ids.get(role))
            if ids and len(ids) >= expected_count:
                return True
            time.sleep(2.0)
        return False

    def start(self, *, start_cell: str = "qasmoke", connect: bool = True) -> int:
        tasks = [l for l in tasklist_csv().splitlines() if re.search(r"Skyrim|TPProcess", l, re.I)]
        self.rec(
            "preflight",
            tasks_skyrim=tasks,
            server_port_busy=port_busy(self.server_port, udp=True),
            devbench_busy={r: port_busy(c["port"]) for r, c in self.clients.items()},
            env_overrides={r: c["env"] for r, c in self.clients.items()},
        )
        if any(re.search(r"SkyrimSE\.exe|SkyrimTogether\.exe", l, re.I) for l in tasks):
            self.rec("abort", reason="another Skyrim game client is running; not touching it")
            return 3
        if port_busy(self.server_port, udp=True) or any(port_busy(c["port"]) for c in self.clients.values()):
            self.rec("abort", reason="required port busy")
            return 3

        # 0. G10 fail-closed containment & isolation proof before launching anything
        iso_ok, iso_details = self.verify_instance_isolation()
        self.rec("instance_isolation", ok=iso_ok, **iso_details)
        if not iso_ok:
            self.rec("abort", reason="instance isolation check failed (path outside envl_root or touches personal docs)")
            return 4

        # 1. Verify coherent build identity across P1, P2, server
        vbi = subprocess.run(
            [
                sys.executable,
                str(VERIFY_BUILD_IDENTITY),
                str(self.clients["P1"]["bin"] / "SkyrimTogether.exe"),
                str(self.clients["P2"]["bin"] / "SkyrimTogether.exe"),
                str(self.server_src / "STServer.dll"),
                str(self.server_src / "SkyrimTogetherServer.exe"),
            ],
            capture_output=True,
            text=True,
        )
        self.rec("build_identity", rc=vbi.returncode, out=vbi.stdout.strip(), err=vbi.stderr.strip())
        if vbi.returncode != 0:
            self.rec("abort", reason="build identity mismatch")
            return 4

        # 2. Fail-closed HKCU backup and verify/reuse existing baseline saves backup
        try:
            _assert_safe_write_target(self.reg_backup, self.envl_root)
            if self.reg_backup.exists():
                raise ValueError("HKCU backup already exists before export")
        except (OSError, ValueError) as exc:
            self.rec("abort", reason=str(exc))
            return 4
        reg_exp = subprocess.run(["reg", "export", HKCU_KEY, str(self.reg_backup)], capture_output=True, text=True)
        if reg_exp.returncode == 0:
            try:
                _assert_safe_write_target(self.reg_backup, self.envl_root)
                exported = self.reg_backup.read_bytes()
                if len(exported) >= 64 and "Windows Registry Editor" in exported[:64].decode("utf-16-le", errors="ignore"):
                    self._reg_backup_sha256 = hashlib.sha256(exported).hexdigest()
            except (OSError, ValueError):
                pass
        self.rec("hkcu_backup", rc=reg_exp.returncode, valid=self._reg_backup_sha256 is not None, path=str(self.reg_backup))
        if self._reg_backup_sha256 is None:
            self.rec("abort", reason="fail-closed HKCU registry backup failed")
            return 4
        baseline_bk = self.envl_root / "saves-backup" / "backup-20261206-225352"
        if baseline_bk.is_dir():
            vr = subprocess.run(
                [sys.executable, str(SAVES_GUARD), "verify", "--backup", str(baseline_bk)],
                capture_output=True,
                text=True,
            )
            if vr.returncode == 0:
                self.saves_backup = str(baseline_bk)
                self.rec("saves_guard_backup", rc=0, reused=True, backup=self.saves_backup, out=vr.stdout.strip()[-300:])
        if not self.saves_backup:
            gb = subprocess.run(
                [sys.executable, str(SAVES_GUARD), "backup", "--to", str(self.envl_root / "saves-backup")],
                capture_output=True,
                text=True,
            )
            m = re.search(r"Content-verified backup: (.+)", gb.stdout)
            self.saves_backup = m.group(1).strip() if m else None
            self.rec("saves_guard_backup", rc=gb.returncode, reused=False, backup=self.saves_backup, out=gb.stdout[-300:])
        if not self.saves_backup:
            self.rec("abort", reason="saves guard backup failed")
            return 4

        # 3. Start isolated server (Protagonist Mode ON, debug logs)
        (self.srv_dir / "config").mkdir(parents=True, exist_ok=True)
        for fname in ("STServer.dll", "SkyrimTogetherServer.exe"):
            shutil.copy2(self.server_src / fname, self.srv_dir / fname)
        if (self.server_src / "resources").is_dir() and not (self.srv_dir / "resources").exists():
            shutil.copytree(self.server_src / "resources", self.srv_dir / "resources")
        ini = (self.server_src / "config" / "STServer.ini").read_text("utf-8")
        ini = re.sub(r"(?m)^uPort=.*$", f"uPort={self.server_port}", ini)
        ini = re.sub(r"(?m)^sPassword=.*$", "sPassword=", ini)
        ini = re.sub(r"(?m)^bProtagonistMode=.*$", "bProtagonistMode=true", ini)
        ini = re.sub(r"(?m)^sLogLevel=.*$", "sLogLevel=debug", ini)
        for k, v in self.extra_ini.items():
            if re.search(rf"(?m)^{re.escape(k)}=.*$", ini):
                ini = re.sub(rf"(?m)^{re.escape(k)}=.*$", f"{k}={v}", ini)
            else:
                ini += f"\n{k}={v}\n"
        (self.srv_dir / "config" / "STServer.ini").write_text(ini, "utf-8")

        if self.server_console:
            srv = subprocess.Popen(
                [str(self.srv_dir / "SkyrimTogetherServer.exe")],
                cwd=str(self.srv_dir),
                creationflags=subprocess.CREATE_NEW_CONSOLE | subprocess.CREATE_NEW_PROCESS_GROUP,
            )
        else:
            self.srv_log_fh = open(self.out_dir / "server-stdout.log", "wb")
            srv = subprocess.Popen(
                [str(self.srv_dir / "SkyrimTogetherServer.exe")],
                cwd=str(self.srv_dir),
                stdout=self.srv_log_fh,
                stderr=subprocess.STDOUT,
                stdin=subprocess.PIPE,
                creationflags=subprocess.CREATE_NEW_PROCESS_GROUP,
            )
        self.started["server"] = srv
        ok = wait_until(
            lambda: (f"started on port {self.server_port}" in self.read_server_log()) and srv.poll() is None,
            30.0,
            0.5,
        )
        self.rec("server_started", pid=srv.pid, listening=bool(ok))
        if not ok:
            return 5

        # 4. Launch P1 then P2 sequentially (HKCU --exePath safety)
        self.snapshot_log_offsets()
        for role, cfg in self.clients.items():
            env = dict(os.environ)
            env["TP_CLIENT_LOG_LEVEL"] = "debug"
            env.update(cfg["env"])
            t0 = time.time()
            proc = subprocess.Popen(
                [str(cfg["bin"] / "SkyrimTogether.exe"), "--exePath", str(cfg["inst"] / "SkyrimSE.exe")],
                cwd=str(cfg["bin"]),
                env=env,
            )
            self.started[role] = proc
            h = wait_until(lambda r=role: (lambda x: x if x.get("ok") else None)(self.db[r].health()), 180.0, 1.0)
            self.rec("client_devbench_up", role=role, pid=proc.pid, latency_s=round(time.time() - t0, 2), health=h)
            if not h or not self.verify_devbench_pid(role, "client_devbench_up"):
                return 6

        # 5. Runtime-only setAlwaysActive(true) on both
        for role in self.clients:
            if self.started[role].poll() is not None:
                self.rec("client_exited_early", role=role, rc=self.started[role].poll())
                return 6
            res = None
            for _ in range(6):
                if self.started[role].poll() is not None:
                    self.rec("client_exited_early", role=role, rc=self.started[role].poll())
                    return 6
                subprocess.run(
                    [
                        "powershell",
                        "-NoProfile",
                        "-Command",
                        f"(New-Object -ComObject WScript.Shell).AppActivate({self.started[role].pid})",
                    ],
                    capture_output=True,
                )
                time.sleep(2.0)
                res = self.db[role].call_tool("game", {"action": "setAlwaysActive", "enabled": True})
                if res.get("ok"):
                    break
            self.rec("set_always_active", role=role, res=res)
            if not res or not res.get("ok"):
                return 6

        # 6. Wait dataLoaded and coc into clean disposable cell (no personal save)
        for role in self.clients:
            ready = wait_until(
                lambda r=role: (
                    {"aborted": True}
                    if self.started[r].poll() is not None
                    else (
                        lambda x: x if x.get("ok") and x.get("data", {}).get("lastLifecycle") == "dataLoaded" else None
                    )(self.db[r].health())
                ),
                120.0,
                2.0,
            )
            self.rec("data_loaded", role=role, health=ready, rc=self.started[role].poll())
            if not ready or ready.get("aborted"):
                return 6
            time.sleep(3.0)
            self.rec("coc", role=role, cell=start_cell, res=self.db[role].call_tool("console", {"command": f"coc {start_cell}"}))

        for role in self.clients:
            st = wait_until(
                lambda r=role: (
                    lambda x: x if x.get("ok") and x.get("data", {}).get("playerLoaded") else None
                )(self.db[r].inspect_state()),
                240.0,
                3.0,
            )
            self.rec("player_loaded", role=role, state=st)
            if not st:
                return 7
        time.sleep(6.0)

        if not connect:
            return 0

        # 7. Connect P1 then P2 independently via strict PID+URL-verified CEF CDP (fail-closed; no blind global F6)
        self.discover_cdp()
        for idx, role in enumerate(("P1", "P2"), start=1):
            if role not in self.cdp:
                self.rec("abort", reason=f"strict PID+URL CDP endpoint missing for {role}")
                return 8
            if not self.connect_client(role, idx):
                return 8

        self.rec("both_connected", ids=self.connection_ids())
        time.sleep(6.0)
        return 0

    def close(self, code: int = 0) -> int:
        if self._closed:
            return code
        self._closed = True
        # Save new client logs BEFORE quitting
        try:
            new_logs = self.read_new_client_logs()
            for role, txt in new_logs.items():
                (self.out_dir / f"{role.lower()}-client.log").write_text(txt, "utf-8")
        except Exception as exc:
            self.rec("log_save_error", error=str(exc))

        for role in ("P1", "P2"):
            if role in self.started and self.started[role].poll() is None:
                try:
                    if self.verify_devbench_pid(role, "pre_quit"):
                        self.rec("quit", role=role, res=self.db[role].call_tool("console", {"command": "qqq"}))
                except Exception as exc:
                    self.rec("quit_error", role=role, error=str(exc))

        for role in ("P1", "P2"):
            proc = self.started.get(role)
            if proc:
                try:
                    proc.wait(timeout=45)
                except subprocess.TimeoutExpired:
                    self.rec("terminate_own_client", role=role, pid=proc.pid)
                    proc.terminate()
                    try:
                        proc.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        proc.kill()
                        proc.wait(timeout=5)
                rc_val = proc.poll()
                self.rec("client_exit", role=role, pid=proc.pid, rc=rc_val)
                if rc_val != 0 and code == 0:
                    code = 9

        # Reap ONLY direct children (TPProcess.exe / SkyrimSE.exe) of our own client PIDs
        own_pids = [str(self.started[r].pid) for r in ("P1", "P2") if r in self.started]
        if own_pids:
            flt = (
                "(" + " or ".join(f"ParentProcessId={p}" for p in own_pids) + ")"
                " and (Name='TPProcess.exe' or Name='SkyrimSE.exe')"
            )
            ps = (
                f'Get-CimInstance Win32_Process -Filter "{flt}" | '
                'ForEach-Object { "$($_.ProcessId)|$($_.ParentProcessId)|$($_.Name)" }'
            )
            time.sleep(4.0)
            out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True).stdout.strip()
            orphans = [line.split("|") for line in out.splitlines() if line.strip()]
            self.rec("orphan_children", orphans=orphans)
            for o in orphans:
                subprocess.run(
                    ["powershell", "-NoProfile", "-Command", f"Stop-Process -Id {int(o[0])} -ErrorAction SilentlyContinue"],
                    capture_output=True,
                )

        srv = self.started.get("server")
        if srv:
            already_exited = srv.poll() is not None
            if not already_exited:
                try:
                    srv.send_signal(signal.CTRL_BREAK_EVENT)
                    srv.wait(timeout=15)
                except Exception:
                    srv.terminate()
            self.rec("server_exit", pid=srv.pid, rc=srv.poll(), already_exited=already_exited)
        if self.srv_log_fh:
            try:
                self.srv_log_fh.close()
            except Exception:
                pass

        # Save final logs after clean exit too
        try:
            new_logs = self.read_new_client_logs()
            for role, txt in new_logs.items():
                (self.out_dir / f"{role.lower()}-client.log").write_text(txt, "utf-8")
            (self.out_dir / "server.log").write_text(self.read_server_log(), "utf-8")
        except Exception as exc:
            self.rec("post_exit_log_save_error", error=str(exc))

        if self._reg_backup_sha256 is not None:
            try:
                _assert_safe_write_target(self.reg_backup, self.envl_root)
                if hashlib.sha256(self.reg_backup.read_bytes()).hexdigest() != self._reg_backup_sha256:
                    raise ValueError("HKCU backup changed after export")
                r = subprocess.run(["reg", "import", str(self.reg_backup)], capture_output=True, text=True)
                restore_rc, restore_err = r.returncode, r.stderr.strip()[:200]
            except (OSError, ValueError) as exc:
                restore_rc, restore_err = 1, str(exc)
            self.rec("hkcu_restore", rc=restore_rc, err=restore_err)
            if restore_rc != 0 and code == 0:
                code = 9
        if self.saves_backup:
            v = subprocess.run(
                [sys.executable, str(SAVES_GUARD), "verify", "--backup", self.saves_backup],
                capture_output=True,
                text=True,
            )
            self.rec("saves_guard_verify", rc=v.returncode, out=v.stdout.strip()[-300:], err=v.stderr.strip()[-300:])
            if v.returncode != 0 and code == 0:
                code = 9
        self.rec("done", code=code)
        return code
