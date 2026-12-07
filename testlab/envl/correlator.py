"""Correlate P1/P2 client logs and dedicated server logs to detect BUG-04, BUG-05, and Inventory v7 defects.

Designed to run offline over captured sessions (such as 2026-12-05 logs) and live inside ENVL runs.
Never compares temporary 0xFFxxxxxx FormIDs across clients as a global key; correlates by ServerId + temporal order.
"""
from __future__ import annotations

from dataclasses import asdict, dataclass, field
from datetime import datetime
from pathlib import Path
import re
from typing import Any

TIMESTAMP_RE = re.compile(r"^\[(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3})\]\s+\[(\w+)\]")

# Client log patterns verified against Code/client/Services/Generic/CharacterService.cpp,
# Code/client/EngineBridge/ActorBindingTracker.cpp, Code/client/Services/Generic/InventoryService.cpp,
# and real 2026-12-05 session logs.
PATTERNS = {
    "spawn_request": re.compile(
        r"CharacterSpawnRequest,\s+server id:\s+([0-9A-Fa-f]+),\s+form id:\s+([0-9A-Fa-f]+),\s+dead:\s+(true|false)"
    ),
    # Production CharacterService.cpp:1087 logs "Spawn Request Is summon false" (no colon).
    "spawn_is_summon": re.compile(
        r"Spawn Request Is summon:?\s+(true|false)|New entity remotely managed,\s+form id:\s+([0-9A-Fa-f]+),\s+server id:\s+([0-9A-Fa-f]+)"
    ),
    # Production CharacterService.cpp:674 logs cookie in hex ("{:X}").
    "received_local": re.compile(
        r"Received for cookie\s+([0-9A-Fa-f]+),\s+server id\s+([0-9A-Fa-f]+)"
    ),
    "local_form": re.compile(
        r"Received local actor,\s+form id:\s+([0-9A-Fa-f]+)"
    ),
    "sending_death": re.compile(
        r"Sending death state\s+(true|false)\s+for local actor\s+([0-9A-Fa-f]+),\s+server id:\s+([0-9A-Fa-f]+)"
    ),
    # Production ActorBindingTracker.cpp logs:
    # "Applying death state true to remote actor <form>, server id: <sid>, ... physics: <0|1>"
    "applying_death": re.compile(
        r"Applying death state\s+(true|false)\s+.*?(?:server id[:\s]+([0-9A-Fa-f]+)|form id[:\s]+([0-9A-Fa-f]+)).*?physics:\s*(\d)",
        re.IGNORECASE,
    ),
    "applying_death_alt": re.compile(
        r"Applying death state\s+(true|false)\s+(?:for|to remote actor)\s+([0-9A-Fa-f]+).*?physics:\s*(\d)",
        re.IGNORECASE,
    ),
    "dropped_death": re.compile(
        r"Dropped death state\s+(true|false)\s+for server id\s+([0-9A-Fa-f]+)\s+at epoch\s+(\d+)"
    ),
    "actor_removed": re.compile(
        r"(?:Temporary Remote Deleted\s+([0-9A-Fa-f]+)|Actor removed,\s+form id:\s+([0-9A-Fa-f]+)|Removing remote actor\s+([0-9A-Fa-f]+))"
    ),
    "lost_native_spawn": re.compile(
        r"(?:lost its native actor|lost its cached actor)",
        re.IGNORECASE,
    ),
    "fault_lose_spawn": re.compile(r"\[fault\]\s+TP_FAULT_LOSE_REMOTE_SPAWN:.*?\((\d+)\s+left\)"),
    "released_pending_claims": re.compile(r"Released (?:the pending claims on|stale) cached form\s+([0-9A-Fa-f]+)"),
    "deferred_exhausted": re.compile(r"Deferred creation of remote actor with server id\s+([0-9A-Fa-f]+)\s+failed\s+(\d+)\s+times"),
    "inv_unstamped": re.compile(r"Dropped an unstamped inventory change for form\s+([0-9A-Fa-f]+)"),
    "inv_refused": re.compile(r"The transport refused inventory request\s+(\d+)\s+for form\s+([0-9A-Fa-f]+)"),
    "inv_overflow": re.compile(r"Lost inventory request\s+(\d+)\s+for form\s+([0-9A-Fa-f]+)"),
    "inv_declined": re.compile(r"Declined inventory correction\s+(\d+)\s+for form\s+([0-9A-Fa-f]+)"),
    "inv_non_converge": re.compile(r"Inventory correction\s+(\d+)\s+for form\s+([0-9A-Fa-f]+)\s+did not converge"),
    "inv_fence": re.compile(
        r"Inventory fence:\s+(\d+)\s+holds.*?(\d+)\s+producer waits.*?(\d+)\s+timeouts"
    ),
}

# Temporal matching window for peer Applying death state relative to owner's Sending death state.
DEATH_APPLY_EARLY_SKEW_S = 2.0
DEATH_APPLY_LATE_WINDOW_S = 15.0


def _parse_ts(line: str) -> tuple[str | None, float | None, str]:
    m = TIMESTAMP_RE.match(line)
    if not m:
        return None, None, ""
    ts_str, level = m.group(1), m.group(2).lower()
    try:
        dt = datetime.strptime(ts_str, "%Y-%m-%d %H:%M:%S.%f")
        return ts_str, dt.timestamp(), level
    except ValueError:
        return ts_str, None, level


def _norm_hex(val: str | None) -> str:
    if not val:
        return ""
    return val.strip().upper().lstrip("0") or "0"


def _is_temp_form(form_hex: str) -> bool:
    if not form_hex:
        return False
    try:
        return (int(form_hex, 16) & 0xFF000000) == 0xFF000000
    except ValueError:
        return False


@dataclass
class SpawnEvent:
    client: str
    line: int
    timestamp: str | None
    epoch_s: float | None
    server_id: str
    form_id: str
    dead: bool
    is_temp: bool
    completed_binding: bool = False


@dataclass
class RemovalEvent:
    client: str
    line: int
    timestamp: str | None
    epoch_s: float | None
    server_id: str
    form_id: str


@dataclass
class DeathEvent:
    client: str
    line: int
    timestamp: str | None
    epoch_s: float | None
    kind: str  # sending | applying | dropped | observed_dead
    server_id: str
    form_id: str
    is_dead: bool
    physics: int | None = None


@dataclass
class ClientLogSummary:
    role: str
    path: str
    lines: int = 0
    errors: int = 0
    warnings: int = 0
    spawns: list[SpawnEvent] = field(default_factory=list)
    removals: list[RemovalEvent] = field(default_factory=list)
    deaths: list[DeathEvent] = field(default_factory=list)
    lost_native_spawns: list[dict[str, Any]] = field(default_factory=list)
    fault_injections: list[dict[str, Any]] = field(default_factory=list)
    released_claims: list[dict[str, Any]] = field(default_factory=list)
    deferred_exhausted: list[dict[str, Any]] = field(default_factory=list)
    inventory_anomalies: list[dict[str, Any]] = field(default_factory=list)
    inventory_refusals: list[dict[str, Any]] = field(default_factory=list)
    fence_reports: list[dict[str, Any]] = field(default_factory=list)


@dataclass
class Finding:
    defect_class: str
    severity: str
    summary: str
    evidence: dict[str, Any]


def parse_client_log(path: Path, role: str) -> ClientLogSummary:
    if not path.is_file():
        raise FileNotFoundError(f"Client log for {role} not found: {path}")

    summary = ClientLogSummary(role=role, path=str(path))
    pending_spawns: dict[tuple[str, str], SpawnEvent] = {}
    last_received_server_id: str = ""
    server_to_form: dict[str, str] = {}
    form_to_server: dict[str, str] = {}

    with path.open("r", encoding="utf-8", errors="replace") as fh:
        for lineno, raw in enumerate(fh, 1):
            summary.lines = lineno
            ts_str, epoch_s, level = _parse_ts(raw)
            if level == "error":
                summary.errors += 1
            elif level in ("warning", "warn"):
                summary.warnings += 1

            m = PATTERNS["received_local"].search(raw)
            if m:
                last_received_server_id = _norm_hex(m.group(2))
                continue

            m = PATTERNS["local_form"].search(raw)
            if m and last_received_server_id:
                fid = _norm_hex(m.group(1))
                server_to_form[last_received_server_id] = fid
                form_to_server[fid] = last_received_server_id
                last_received_server_id = ""
                continue

            m = PATTERNS["spawn_request"].search(raw)
            if m:
                sid = _norm_hex(m.group(1))
                fid = _norm_hex(m.group(2))
                dead = m.group(3).lower() == "true"
                ev = SpawnEvent(
                    client=role,
                    line=lineno,
                    timestamp=ts_str,
                    epoch_s=epoch_s,
                    server_id=sid,
                    form_id=fid,
                    dead=dead,
                    is_temp=_is_temp_form(fid),
                )
                summary.spawns.append(ev)
                pending_spawns[(sid, fid)] = ev
                server_to_form[sid] = fid
                form_to_server[fid] = sid
                if dead:
                    summary.deaths.append(
                        DeathEvent(role, lineno, ts_str, epoch_s, "observed_dead", sid, fid, True)
                    )
                continue

            m = PATTERNS["spawn_is_summon"].search(raw)
            if m:
                if m.group(2) and m.group(3):
                    fid, sid = _norm_hex(m.group(2)), _norm_hex(m.group(3))
                    if (sid, fid) in pending_spawns:
                        pending_spawns[(sid, fid)].completed_binding = True
                    server_to_form[sid] = fid
                    form_to_server[fid] = sid
                elif summary.spawns:
                    summary.spawns[-1].completed_binding = True
                continue

            m = PATTERNS["actor_removed"].search(raw)
            if m:
                fid = _norm_hex(m.group(1) or m.group(2) or m.group(3))
                sid = form_to_server.get(fid, "")
                if sid:
                    summary.removals.append(RemovalEvent(role, lineno, ts_str, epoch_s, sid, fid))
                continue

            m = PATTERNS["sending_death"].search(raw)
            if m:
                is_dead = m.group(1).lower() == "true"
                fid = _norm_hex(m.group(2))
                sid = _norm_hex(m.group(3))
                summary.deaths.append(
                    DeathEvent(role, lineno, ts_str, epoch_s, "sending", sid, fid, is_dead)
                )
                continue

            m = PATTERNS["applying_death"].search(raw) or PATTERNS["applying_death_alt"].search(raw)
            if m:
                is_dead = m.group(1).lower() == "true"
                if m.re is PATTERNS["applying_death"]:
                    raw_sid = _norm_hex(m.group(2))
                    raw_fid = _norm_hex(m.group(3))
                    sid = raw_sid or form_to_server.get(raw_fid, "")
                    fid = raw_fid or server_to_form.get(sid, "")
                    phys = int(m.group(4))
                else:
                    tok = _norm_hex(m.group(2))
                    sid = form_to_server.get(tok, tok)
                    fid = server_to_form.get(sid, tok)
                    phys = int(m.group(3))
                summary.deaths.append(
                    DeathEvent(role, lineno, ts_str, epoch_s, "applying", sid, fid, is_dead, phys)
                )
                continue

            m = PATTERNS["dropped_death"].search(raw)
            if m:
                summary.deaths.append(
                    DeathEvent(
                        role, lineno, ts_str, epoch_s, "dropped", _norm_hex(m.group(2)), "", m.group(1).lower() == "true"
                    )
                )
                continue

            if PATTERNS["lost_native_spawn"].search(raw):
                summary.lost_native_spawns.append(
                    {"line": lineno, "timestamp": ts_str, "text": raw.strip()}
                )
                continue

            m = PATTERNS["fault_lose_spawn"].search(raw)
            if m:
                summary.fault_injections.append(
                    {"line": lineno, "timestamp": ts_str, "remaining": int(m.group(1)), "text": raw.strip()}
                )
                continue

            m = PATTERNS["released_pending_claims"].search(raw)
            if m:
                summary.released_claims.append(
                    {"line": lineno, "timestamp": ts_str, "form_id": _norm_hex(m.group(1)), "text": raw.strip()}
                )
                continue

            m = PATTERNS["deferred_exhausted"].search(raw)
            if m:
                summary.deferred_exhausted.append(
                    {
                        "line": lineno,
                        "timestamp": ts_str,
                        "server_id": _norm_hex(m.group(1)),
                        "attempts": int(m.group(2)),
                    }
                )
                continue

            if PATTERNS["inv_refused"].search(raw):
                # Transient transport refusal is recoverable via OrderedOutbox; record as telemetry, not a defect.
                summary.inventory_refusals.append(
                    {"line": lineno, "timestamp": ts_str, "text": raw.strip()}
                )
                continue

            for kind in ("inv_unstamped", "inv_overflow", "inv_declined", "inv_non_converge"):
                if PATTERNS[kind].search(raw):
                    summary.inventory_anomalies.append(
                        {"kind": kind, "line": lineno, "timestamp": ts_str, "text": raw.strip()}
                    )
                    break

            m = PATTERNS["inv_fence"].search(raw)
            if m:
                summary.fence_reports.append(
                    {
                        "line": lineno,
                        "timestamp": ts_str,
                        "holds": int(m.group(1)),
                        "waits": int(m.group(2)),
                        "timeouts": int(m.group(3)),
                    }
                )

    return summary


def _peer_had_active_live_spawn(peer: ClientLogSummary, server_id: str, at_epoch_s: float | None) -> list[SpawnEvent]:
    """Return prior live spawns for server_id on peer that were not removed before at_epoch_s."""
    prior_spawns = [
        s
        for s in peer.spawns
        if s.server_id == server_id
        and not s.dead
        and (at_epoch_s is None or s.epoch_s is None or s.epoch_s <= at_epoch_s)
    ]
    if not prior_spawns:
        return []

    last_spawn = prior_spawns[-1]
    # If peer removed the actor after its last live spawn and before the owner killed it, peer was out of range.
    for rem in peer.removals:
        if rem.server_id != server_id:
            continue
        if last_spawn.epoch_s is not None and rem.epoch_s is not None and at_epoch_s is not None:
            if last_spawn.epoch_s <= rem.epoch_s <= at_epoch_s:
                return []
    return prior_spawns


def _matching_peer_applies(peer: ClientLogSummary, server_id: str, owner_epoch_s: float | None) -> list[DeathEvent]:
    matches: list[DeathEvent] = []
    for d in peer.deaths:
        if d.kind != "applying" or d.server_id != server_id or not d.is_dead:
            continue
        if owner_epoch_s is not None and d.epoch_s is not None:
            delta = d.epoch_s - owner_epoch_s
            if not (-DEATH_APPLY_EARLY_SKEW_S <= delta <= DEATH_APPLY_LATE_WINDOW_S):
                continue
        matches.append(d)
    return matches


def detect_findings(clients: list[ClientLogSummary]) -> list[Finding]:
    """Run deterministic BUG-04, BUG-05, and Inventory v7 detectors across correlated client logs."""
    findings: list[Finding] = []

    # 1. BUG-05 detector: temporary spawn without binding completion AND rapid temporary FormID reuse collision.
    for client in clients:
        temp_spawns = [s for s in client.spawns if s.is_temp]
        for idx, sp in enumerate(temp_spawns):
            if not sp.completed_binding:
                collision = None
                for nxt in temp_spawns[idx + 1 :]:
                    if nxt.form_id == sp.form_id and nxt.server_id != sp.server_id:
                        dt_ms = (
                            round((nxt.epoch_s - sp.epoch_s) * 1000.0, 2)
                            if (sp.epoch_s is not None and nxt.epoch_s is not None)
                            else None
                        )
                        if dt_ms is None or dt_ms <= 5000.0:
                            collision = {
                                "reused_by_server_id": nxt.server_id,
                                "reuse_line": nxt.line,
                                "delta_ms": dt_ms,
                            }
                            break
                findings.append(
                    Finding(
                        defect_class="BUG-05-LOST-TEMP-SPAWN",
                        severity="HIGH",
                        summary=(
                            f"{client.role}: temporary spawn server_id={sp.server_id} form_id={sp.form_id} "
                            f"did not complete binding"
                            + (
                                f" and FormID was reused by server_id={collision['reused_by_server_id']} "
                                f"in {collision['delta_ms']} ms"
                                if collision
                                else ""
                            )
                        ),
                        evidence={
                            "client": client.role,
                            "line": sp.line,
                            "timestamp": sp.timestamp,
                            "server_id": sp.server_id,
                            "form_id": sp.form_id,
                            "collision": collision,
                        },
                    )
                )

    # 2. BUG-04 detector: temporally matched owner death vs peer active live spawn & Applying death state.
    for owner in clients:
        for ev in owner.deaths:
            if ev.kind != "sending" or not ev.is_dead:
                continue
            for peer in clients:
                if peer.role == owner.role:
                    continue
                active_spawns = _peer_had_active_live_spawn(peer, ev.server_id, ev.epoch_s)
                matched_applies = _matching_peer_applies(peer, ev.server_id, ev.epoch_s)

                for ap in matched_applies:
                    if ap.physics == 0:
                        findings.append(
                            Finding(
                                defect_class="BUG-04-DEATH-NO-PHYSICS",
                                severity="HIGH",
                                summary=(
                                    f"{peer.role}: Applying death state for server_id={ev.server_id} "
                                    f"ran with physics=0 (risk of standing corpse)"
                                ),
                                evidence={
                                    "owner": owner.role,
                                    "peer": peer.role,
                                    "server_id": ev.server_id,
                                    "owner_line": ev.line,
                                    "peer_line": ap.line,
                                },
                            )
                        )

                if active_spawns and not matched_applies:
                    peer_dropped = [
                        d
                        for d in peer.deaths
                        if d.kind == "dropped"
                        and d.server_id == ev.server_id
                        and (
                            ev.epoch_s is None
                            or d.epoch_s is None
                            or (-DEATH_APPLY_EARLY_SKEW_S <= (d.epoch_s - ev.epoch_s) <= DEATH_APPLY_LATE_WINDOW_S)
                        )
                    ]
                    findings.append(
                        Finding(
                            defect_class="BUG-04-MISSING-REMOTE-DEATH-APPLY",
                            severity="HIGH",
                            summary=(
                                f"{owner.role} sent death=true for server_id={ev.server_id} (form={ev.form_id}) "
                                f"while {peer.role} held an active live spawn, but {peer.role} never logged "
                                f"Applying death state within {DEATH_APPLY_LATE_WINDOW_S:.0f}s"
                            ),
                            evidence={
                                "owner": owner.role,
                                "owner_line": ev.line,
                                "owner_timestamp": ev.timestamp,
                                "peer": peer.role,
                                "server_id": ev.server_id,
                                "form_id": ev.form_id,
                                "peer_live_spawn_lines": [s.line for s in active_spawns],
                                "peer_dropped_death_lines": [d.line for d in peer_dropped],
                            },
                        )
                    )

    # 3. Inventory v7 detector: producer bypasses, overflows, declines, non-convergence, fence timeouts.
    for client in clients:
        for anom in client.inventory_anomalies:
            sev = "HIGH" if anom["kind"] in ("inv_unstamped", "inv_overflow") else "MEDIUM"
            findings.append(
                Finding(
                    defect_class=f"INV-V7-{anom['kind'].upper()}",
                    severity=sev,
                    summary=f"{client.role}: {anom['kind']} at line {anom['line']}",
                    evidence={"client": client.role, **anom},
                )
            )
        for rep in client.fence_reports:
            if rep["timeouts"] > 0:
                findings.append(
                    Finding(
                        defect_class="INV-V7-FENCE-TIMEOUT",
                        severity="MEDIUM",
                        summary=f"{client.role}: inventory fence recorded {rep['timeouts']} timeout(s)",
                        evidence={"client": client.role, **rep},
                    )
                )

    return findings


def correlate_session(client_logs: dict[str, Path], server_log: Path | None = None) -> dict[str, Any]:
    if not client_logs:
        raise ValueError("At least one client log must be provided")
    summaries = [parse_client_log(path, role) for role, path in client_logs.items()]
    findings = detect_findings(summaries)
    server_info: dict[str, Any] = {"present": False}
    if server_log is not None:
        if not server_log.is_file():
            raise FileNotFoundError(f"Server log not found: {server_log}")
        text = server_log.read_text("utf-8", errors="replace")
        server_info = {
            "present": True,
            "path": str(server_log),
            "lines": text.count("\n"),
            "parse_errors": text.count("Couldn't parse"),
            "ignored_duplicate_inv": len(re.findall(r"Ignored duplicate inventory operation", text)),
            "stale_epoch_inv": len(re.findall(r"Rejected inventory change.*stale epoch", text)),
            "ignored_death": len(re.findall(r"Ignored death state", text)),
            "correction_drops": len(re.findall(r"Inventory correction (?:expired|reclaimed)", text)),
        }

    return {
        "clients": [
            {
                "role": c.role,
                "path": c.path,
                "lines": c.lines,
                "errors": c.errors,
                "warnings": c.warnings,
                "spawn_count": len(c.spawns),
                "temp_spawn_count": sum(1 for s in c.spawns if s.is_temp),
                "removal_count": len(c.removals),
                "death_events": len(c.deaths),
                "lost_native_spawns": len(c.lost_native_spawns),
                "fault_injections": len(c.fault_injections),
                "released_claims": len(c.released_claims),
                "deferred_exhausted": len(c.deferred_exhausted),
                "inventory_anomalies": len(c.inventory_anomalies),
                "inventory_refusals_telemetry": len(c.inventory_refusals),
            }
            for c in summaries
        ],
        "server": server_info,
        "finding_count": len(findings),
        "findings": [asdict(f) for f in findings],
    }
