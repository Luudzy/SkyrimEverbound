"""Isolated multi-instance ENVL profile builder (never modifies original Steam Skyrim or personal saves).

Creates per-instance DevBench configuration directories with distinct loopback ports (e.g. P1=8920, P2=8921)
so simultaneous Skyrim SE 1.7.104.0 instances do not overwrite each other's DevBench runtime.json.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import stat
from typing import Any, Iterable

_FILE_ATTRIBUTE_REPARSE_POINT = 0x0400


def _is_reparse_or_symlink(path: Path) -> bool:
    """Return True if path is a symlink or a Windows NTFS junction/reparse point."""
    try:
        if path.is_symlink():
            return True
        st = os.lstat(path)
        if stat.S_ISLNK(st.st_mode):
            return True
        attrs = getattr(st, "st_file_attributes", 0)
        return bool(attrs & _FILE_ATTRIBUTE_REPARSE_POINT)
    except OSError:
        return False


def _personal_skyrim_docs() -> Path | None:
    userprofile = os.environ.get("USERPROFILE", "")
    if not userprofile:
        return None
    return (Path(userprofile) / "Documents" / "My Games" / "Skyrim Special Edition").resolve()


def _is_protected_path(candidate: Path, protected_roots: Iterable[Path] = ()) -> bool:
    resolved = candidate.resolve()
    parts_lower = [p.lower() for p in resolved.parts]
    for i in range(len(parts_lower) - 1):
        if parts_lower[i] == "steamapps" and parts_lower[i + 1] == "common":
            return True
    personal = _personal_skyrim_docs()
    if personal is not None:
        try:
            if resolved == personal or resolved.is_relative_to(personal):
                return True
        except ValueError:
            pass
    for root in protected_roots:
        try:
            if resolved.is_relative_to(root.resolve()):
                return True
        except ValueError:
            continue
    return False


def _assert_safe_write_target(target: Path, instance_root: Path, protected_roots: Iterable[Path] = ()) -> None:
    """Fail-closed containment guard: reject links/junctions anywhere along the write path or protected targets."""
    if _is_reparse_or_symlink(instance_root):
        raise ValueError(f"Refusing to stage into symlink/junction instance root: {instance_root}")
    root_resolved = instance_root.resolve()
    if _is_protected_path(root_resolved, protected_roots):
        raise ValueError(f"Refusing to modify protected Steam/personal directory: {instance_root}")

    try:
        rel = target.relative_to(instance_root)
    except ValueError as exc:
        raise ValueError(f"Target {target} escapes instance root {instance_root}") from exc

    cur = instance_root
    for part in rel.parts:
        cur = cur / part
        if _is_reparse_or_symlink(cur):
            raise ValueError(f"Refusing to traverse symlink/junction path component: {cur}")

    target_resolved = target.resolve()
    if not target_resolved.is_relative_to(root_resolved):
        raise ValueError(f"Resolved target {target_resolved} escapes instance root {root_resolved}")
    if _is_protected_path(target_resolved, protected_roots):
        raise ValueError(f"Resolved target {target_resolved} touches protected Steam/personal directory")


def stage_devbench_instance_config(
    instance_root: Path,
    port: int,
    devbench_dll_source: Path | None = None,
    log_level: str = "info",
    dry_run: bool = False,
    protected_roots: Iterable[Path] = (),
) -> dict[str, Any]:
    """Prepare isolated DevBench config.json (and optional DLL copy) under instance_root/Data/SKSE/Plugins."""
    if not (1024 <= port <= 65535):
        raise ValueError(f"DevBench port must be in 1024..65535, got {port}")

    plugins_dir = instance_root / "Data" / "SKSE" / "Plugins"
    devbench_dir = plugins_dir / "devbench"
    config_path = devbench_dir / "config.json"
    dll_target = plugins_dir / "devbench.dll"

    _assert_safe_write_target(devbench_dir, instance_root, protected_roots)
    _assert_safe_write_target(config_path, instance_root, protected_roots)
    if devbench_dll_source is not None:
        _assert_safe_write_target(dll_target, instance_root, protected_roots)

    config_payload = {
        "enabled": True,
        "port": port,
        "logLevel": log_level,
    }
    plan: dict[str, Any] = {
        "instance_root": str(instance_root),
        "port": port,
        "config_path": str(config_path),
        "dll_target": str(dll_target),
        "dll_source": str(devbench_dll_source) if devbench_dll_source else None,
        "dry_run": dry_run,
        "applied": False,
    }

    if dry_run:
        return plan

    devbench_dir.mkdir(parents=True, exist_ok=True)
    config_path.write_text(json.dumps(config_payload, indent=2) + "\n", encoding="utf-8")
    if devbench_dll_source is not None:
        if not devbench_dll_source.is_file():
            raise FileNotFoundError(f"DevBench DLL not found at {devbench_dll_source}")
        if devbench_dll_source.resolve() != dll_target.resolve():
            shutil.copy2(devbench_dll_source, dll_target)
    plan["applied"] = True
    return plan


def build_two_client_launch_plan(
    launcher_exe: Path,
    p1_game_exe: Path,
    p2_game_exe: Path,
    p1_port: int = 8920,
    p2_port: int = 8921,
    fault_lose_remote_spawn: int = 0,
) -> dict[str, Any]:
    """Generate deterministic sequential launch arguments & isolated env vars for two-client native runs.

    Note on HKCU registry race (Code/immersive_launcher/PathArgument.cpp:73):
    `--exePath` writes TitlePath/TitleExe to HKEY_CURRENT_USER during HandleArguments and SelectInstall
    reads them back later. Therefore P1 and P2 MUST launch sequentially (wait for P1 DevBench runtime.json
    or game window before starting P2) and HKCU SkyrimTogether keys should be backed up/restored.
    """
    if not (1024 <= p1_port <= 65535) or not (1024 <= p2_port <= 65535):
        raise ValueError(f"DevBench ports must be in 1024..65535, got ({p1_port}, {p2_port})")
    if p1_port == p2_port:
        raise ValueError(f"P1 and P2 must use distinct DevBench ports, both set to {p1_port}")
    if p1_game_exe.resolve().parent == p2_game_exe.resolve().parent:
        raise ValueError(f"P1 and P2 must use distinct isolated game roots (both under {p1_game_exe.resolve().parent})")

    p1_env = {"TP_CLIENT_LOG_LEVEL": "debug"}
    if fault_lose_remote_spawn > 0:
        p1_env["TP_FAULT_LOSE_REMOTE_SPAWN"] = str(fault_lose_remote_spawn)
    return {
        "launch_mode": "sequential_staggered",
        "stagger_readiness_gate": "wait_for_p1_devbench_health_before_launching_p2",
        "requires_supervised_desktop": True,
        "requires_saves_guard_backup": True,
        "requires_hkcu_registry_backup": True,
        "requires_bAlwaysActive": True,
        "clients": [
            {
                "role": "P1",
                "command": [str(launcher_exe), "--exePath", str(p1_game_exe)],
                "env_overrides": p1_env,
                "devbench_port": p1_port,
            },
            {
                "role": "P2",
                "command": [str(launcher_exe), "--exePath", str(p2_game_exe)],
                "env_overrides": {"TP_CLIENT_LOG_LEVEL": "debug"},
                "devbench_port": p2_port,
            },
        ],
    }
