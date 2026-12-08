"""Static guard: every InventoryChangeEvent producer goes through InventoryMutation.

EVB-REV-INV-RECOVERY-04 F-A: PlayerCharacter::PickUpObject dispatched its InventoryChangeEvent straight through the
runner, so the event carried no operation id and the client never sent it. The tracker must stamp every local
inventory change (causal order and FIFO admission), so the only place allowed to hand an InventoryChangeEvent to the
runner is InventoryMutation::Queue in InventoryService.cpp.
"""
from __future__ import annotations

import re
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CLIENT = REPO / "Code" / "client"
# InventoryMutation::Queue enqueues the event after Tracker::Begin stamped it.
ALLOWED = {Path("Services") / "Generic" / "InventoryService.cpp"}
SOURCES = {".cpp", ".h", ".hpp", ".inl"}

DECLARATION = re.compile(r"\b(?:InventoryChangeEvent|InventoryTransferEvent)\s*&?&?\s+(\w+)\s*[\(\{=;,)]")
DISPATCH = re.compile(r"\.\s*(?:Trigger|Queue)\s*\(")
COMMENT = re.compile(r"//[^\n]*|/\*.*?\*/", re.S)


def _arguments(text: str, open_paren: int) -> str:
    depth = 0
    for index in range(open_paren, len(text)):
        if text[index] == "(":
            depth += 1
        elif text[index] == ")":
            depth -= 1
            if depth == 0:
                return text[open_paren + 1 : index]
    return text[open_paren + 1 :]


def find_direct_dispatches(root: Path) -> list[str]:
    violations = []
    for path in sorted(root.rglob("*")):
        if path.suffix not in SOURCES or path.relative_to(root) in ALLOWED:
            continue
        text = COMMENT.sub("", path.read_text(encoding="utf-8", errors="replace"))
        if "InventoryChangeEvent" not in text and "InventoryTransferEvent" not in text:
            continue
        names = set(DECLARATION.findall(text))
        for match in DISPATCH.finditer(text):
            arguments = _arguments(text, match.end() - 1)
            if (
                "InventoryChangeEvent" in arguments
                or "InventoryTransferEvent" in arguments
                or any(re.search(rf"\b{re.escape(name)}\b", arguments) for name in names)
            ):
                line = text.count("\n", 0, match.start()) + 1
                violations.append(f"{path.relative_to(root).as_posix()}:{line}: {' '.join(arguments.split())[:100]}")
    return violations


def test_inventory_change_events_reach_the_runner_only_through_inventory_mutation():
    assert find_direct_dispatches(CLIENT) == []


def test_guard_detects_the_direct_dispatch_it_exists_for(tmp_path):
    hook = tmp_path / "Games" / "Skyrim" / "PlayerCharacter.cpp"
    hook.parent.mkdir(parents=True)
    hook.write_text(
        "char HookPickUpObject() {\n"
        "    InventoryChangeEvent event(apThis->formID, std::move(item), false, shouldUpdateClients);\n"
        "    // World::Get().GetRunner().Trigger(std::move(event)); in a comment is fine\n"
        "    World::Get().GetRunner().Trigger(std::move(event));\n"
        "    World::Get().GetRunner().Queue(InventoryChangeEvent(1, {}));\n"
        "    InventoryMutation::Queue(capture, runner, cSession, std::move(event));\n"
        "}\n",
        encoding="utf-8",
    )
    allowed = tmp_path / "Services" / "Generic" / "InventoryService.cpp"
    allowed.parent.mkdir(parents=True)
    allowed.write_text("void Queue(InventoryChangeEvent aEvent) { aRunner.Queue(std::move(aEvent)); }\n", encoding="utf-8")

    violations = find_direct_dispatches(tmp_path)
    assert [v.split(":")[:2] for v in violations] == [
        ["Games/Skyrim/PlayerCharacter.cpp", "4"],
        ["Games/Skyrim/PlayerCharacter.cpp", "5"],
    ]
