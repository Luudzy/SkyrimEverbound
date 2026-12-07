"""DevBench v1.39.0 HTTP REST adapter and multi-client state comparator for ENVL."""
from __future__ import annotations

from dataclasses import dataclass
import http.client
import json
import math
from pathlib import Path
import re
from typing import Any, Literal

TOOL_NAME_RE = re.compile(r"^[A-Za-z0-9_-]+$")
REQUIRED_ACTOR_FIELDS = ("alive", "loaded3D", "position", "health")


@dataclass(frozen=True)
class StateTolerance:
    """Justified tolerances for latency + adaptive playback interpolation (never instant equality)."""
    position_units: float = 48.0       # ~0.7m in Skyrim units (1 unit ~ 1.428 cm)
    yaw_degrees: float = 20.0          # angular tolerance across playback window
    health_delta: float = 1.0          # matches ActorNativeGuard::kRemoteHealthTolerance * 2


class DevBenchClient:
    def __init__(self, port: int = 8920, host: str = "127.0.0.1", timeout_s: float = 4.0):
        self.host = host
        self.port = port
        self.timeout_s = timeout_s

    @classmethod
    def from_game_dir(cls, game_dir: Path, timeout_s: float = 4.0) -> "DevBenchClient":
        runtime_json = game_dir / "Data" / "SKSE" / "Plugins" / "devbench" / "runtime.json"
        if not runtime_json.is_file():
            raise FileNotFoundError(f"DevBench runtime.json not found at {runtime_json}")
        data = json.loads(runtime_json.read_text("utf-8"))
        port = int(data.get("port", 0))
        if not (1 <= port <= 65535):
            raise ValueError(f"Invalid DevBench port in {runtime_json}: {port}")
        return cls(port=port, timeout_s=timeout_s)

    def _request(self, path: str, payload: dict[str, Any] | None = None) -> dict[str, Any]:
        conn = http.client.HTTPConnection(self.host, self.port, timeout=self.timeout_s)
        try:
            body = json.dumps(payload).encode("utf-8") if payload is not None else None
            headers = {"Content-Type": "application/json"} if body is not None else {}
            conn.request("POST" if body is not None else "GET", path, body=body, headers=headers)
            resp = conn.getresponse()
            raw = resp.read()
            text = raw.decode("utf-8", errors="replace") if raw else ""
            if not text:
                return {"ok": resp.status == 200, "status": resp.status, "data": {}}
            try:
                parsed = json.loads(text)
            except ValueError as exc:
                return {"ok": False, "status": resp.status, "error": f"non-JSON response: {exc}", "raw": text[:256]}
            return {"ok": resp.status == 200, "status": resp.status, "data": parsed}
        except (OSError, http.client.HTTPException) as exc:
            return {"ok": False, "status": None, "error": str(exc)}
        finally:
            conn.close()

    def health(self) -> dict[str, Any]:
        return self._request("/api/health")

    def tools(self) -> dict[str, Any]:
        return self._request("/api/tools")

    def events(self) -> dict[str, Any]:
        return self._request("/api/events")

    def call_tool(self, tool: str, args: dict[str, Any]) -> dict[str, Any]:
        if not TOOL_NAME_RE.fullmatch(tool):
            raise ValueError(f"Invalid DevBench tool name: {tool!r}")
        return self._request(f"/api/tool/{tool}", args)

    def inspect_state(self) -> dict[str, Any]:
        return self.call_tool("inspect", {"kind": "state"})

    def inspect_scene(self) -> dict[str, Any]:
        return self.call_tool("inspect", {"kind": "scene"})

    def inspect_ref(self, form_id: str) -> dict[str, Any]:
        return self.call_tool("inspect", {"kind": "refs", "formId": form_id})

    def inspect_nodes(self, form_id: str, limit: int = 64) -> dict[str, Any]:
        return self.call_tool("inspect", {"kind": "nodes", "formId": form_id, "limit": limit})

    def inspect_inventory(self, form_id: str) -> dict[str, Any]:
        return self.call_tool("inspect", {"kind": "inventory", "formId": form_id})

    def papyrus_call(self, script: str, function: str, self_form: str, args: list[Any] | None = None) -> dict[str, Any]:
        payload: dict[str, Any] = {
            "action": "call",
            "script": script,
            "function": function,
            "self": {"form": self_form},
        }
        if args is not None:
            payload["args"] = args
        return self.call_tool("papyrus", payload)


def _angular_diff_deg(a: float, b: float) -> float:
    diff = abs((a - b) % 360.0)
    return min(diff, 360.0 - diff)


def compare_actor_states(
    p1: dict[str, Any],
    p2: dict[str, Any],
    server_id: str,
    tol: StateTolerance = StateTolerance(),
    rotation_units: Literal["radians", "degrees"] = "radians",
) -> dict[str, Any]:
    """Compare correlated DevBench actor snapshots from P1 and P2.

    Missing required fields stay UNKNOWN (converged=False, status="UNKNOWN") rather than false-passing.
    Non-finite numeric values are flagged as explicit divergences.
    """
    if rotation_units not in ("radians", "degrees"):
        raise ValueError(f"rotation_units must be 'radians' or 'degrees', got {rotation_units!r}")

    divergences: list[dict[str, Any]] = []
    missing_fields: list[str] = []
    metrics: dict[str, Any] = {"rotation_units": rotation_units}

    # 1. Alive / death state (zero tolerance)
    if "alive" in p1 and "alive" in p2 and p1["alive"] is not None and p2["alive"] is not None:
        metrics["p1_alive"] = bool(p1["alive"])
        metrics["p2_alive"] = bool(p2["alive"])
        if bool(p1["alive"]) != bool(p2["alive"]):
            divergences.append(
                {
                    "field": "alive",
                    "severity": "HIGH",
                    "p1": bool(p1["alive"]),
                    "p2": bool(p2["alive"]),
                    "reason": "Logical death state disagrees between clients",
                }
            )
    else:
        missing_fields.append("alive")

    # 2. 3D loaded state (detect BUG-05 invisible actor or EVR-02 unloaded-3D death)
    if "loaded3D" in p1 and "loaded3D" in p2 and p1["loaded3D"] is not None and p2["loaded3D"] is not None:
        metrics["p1_loaded3D"] = bool(p1["loaded3D"])
        metrics["p2_loaded3D"] = bool(p2["loaded3D"])
        if bool(p1["loaded3D"]) != bool(p2["loaded3D"]):
            divergences.append(
                {
                    "field": "loaded3D",
                    "severity": "HIGH",
                    "p1": bool(p1["loaded3D"]),
                    "p2": bool(p2["loaded3D"]),
                    "reason": "3D representation loaded on one client only",
                }
            )
    else:
        missing_fields.append("loaded3D")

    # 3. Position Euclidean distance
    pos1, pos2 = p1.get("position"), p2.get("position")
    if isinstance(pos1, (list, tuple)) and isinstance(pos2, (list, tuple)) and len(pos1) == 3 and len(pos2) == 3:
        vals1 = [float(x) for x in pos1]
        vals2 = [float(x) for x in pos2]
        if not all(math.isfinite(x) for x in vals1 + vals2):
            divergences.append({"field": "position", "severity": "HIGH", "reason": "Non-finite position coordinate"})
        else:
            dist = math.sqrt(sum((a - b) ** 2 for a, b in zip(vals1, vals2)))
            metrics["position_distance"] = round(dist, 3)
            if dist > tol.position_units:
                divergences.append(
                    {
                        "field": "position",
                        "severity": "MEDIUM",
                        "distance": round(dist, 3),
                        "tolerance": tol.position_units,
                        "p1": vals1,
                        "p2": vals2,
                    }
                )
    else:
        missing_fields.append("position")

    # 4. Heading / yaw (rotation[2]) with explicit unit contract (no heuristic guessing!)
    rot1, rot2 = p1.get("rotation"), p2.get("rotation")
    if isinstance(rot1, (list, tuple)) and isinstance(rot2, (list, tuple)) and len(rot1) >= 3 and len(rot2) >= 3:
        r1, r2 = float(rot1[2]), float(rot2[2])
        if not (math.isfinite(r1) and math.isfinite(r2)):
            divergences.append({"field": "yaw", "severity": "HIGH", "reason": "Non-finite rotation value"})
        else:
            if rotation_units == "radians":
                r1, r2 = math.degrees(r1), math.degrees(r2)
            yaw_delta = _angular_diff_deg(r1, r2)
            metrics["yaw_delta_deg"] = round(yaw_delta, 2)
            if yaw_delta > tol.yaw_degrees:
                divergences.append(
                    {
                        "field": "yaw",
                        "severity": "MEDIUM",
                        "delta_deg": round(yaw_delta, 2),
                        "tolerance_deg": tol.yaw_degrees,
                    }
                )

    # 5. Health convergence
    if "health" in p1 and "health" in p2 and p1["health"] is not None and p2["health"] is not None:
        h1, h2 = float(p1["health"]), float(p2["health"])
        if not (math.isfinite(h1) and math.isfinite(h2)):
            divergences.append({"field": "health", "severity": "HIGH", "reason": "Non-finite health value"})
        else:
            h_diff = abs(h1 - h2)
            metrics["health_diff"] = round(h_diff, 3)
            if h_diff > tol.health_delta:
                divergences.append(
                    {
                        "field": "health",
                        "severity": "MEDIUM",
                        "p1": h1,
                        "p2": h2,
                        "diff": round(h_diff, 3),
                        "tolerance": tol.health_delta,
                    }
                )
    else:
        missing_fields.append("health")

    # 6. Attack state (creature combat desync BUG-03)
    if "attackState" in p1 and "attackState" in p2 and p1["attackState"] is not None and p2["attackState"] is not None:
        metrics["p1_attackState"] = p1["attackState"]
        metrics["p2_attackState"] = p2["attackState"]
        if p1["attackState"] != p2["attackState"]:
            divergences.append(
                {
                    "field": "attackState",
                    "severity": "LOW",
                    "p1": p1["attackState"],
                    "p2": p2["attackState"],
                    "reason": "Combat attack state mismatch (evaluate across playback window)",
                }
            )

    if divergences:
        status = "DIVERGED"
    elif missing_fields:
        status = "UNKNOWN"
    else:
        status = "CONVERGED"

    return {
        "server_id": server_id,
        "status": status,
        "converged": status == "CONVERGED",
        "missing_fields": missing_fields,
        "metrics": metrics,
        "divergences": divergences,
    }
