#!/usr/bin/env python3
"""Antigravity Stop hook: auto-continue when unchecked items remain in TODO.md."""

import hashlib
import json
import os
import re
import subprocess
import sys

UNCHECKED_RE = re.compile(r"^\s*- \[ \] (.+)$", re.MULTILINE)


def emit(payload: dict) -> None:
    sys.stdout.write(json.dumps(payload, ensure_ascii=True) + "\n")


def git_bytes(repo_root: str, args: list[str]) -> bytes:
    try:
        res = subprocess.run(
            ["git", "-C", repo_root] + args,
            capture_output=True,
            timeout=3,
            check=False,
        )
        return res.stdout or b""
    except Exception:
        return b""


def main() -> int:
    try:
        hook_input = json.load(sys.stdin)
        if not isinstance(hook_input, dict):
            emit({"decision": "stop"})
            return 0
    except Exception:
        emit({"decision": "stop"})
        return 0

    term = hook_input.get("terminationReason", "")
    if term and term != "NO_TOOL_CALL":
        emit({"decision": "stop"})
        return 0

    if hook_input.get("fullyIdle") is False:
        emit({"decision": "stop"})
        return 0

    cwd = str(hook_input.get("cwd", ""))
    if "/worktrees/" in cwd:
        emit({"decision": "stop"})
        return 0

    try:
        exec_num = int(hook_input.get("executionNum", 0))
    except Exception:
        exec_num = 0
    if exec_num >= 10:
        emit({"decision": "stop"})
        return 0

    repo_root = os.path.dirname(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    )
    if os.path.exists(os.path.join(repo_root, ".agents", "PAUSE_TODOS")):
        emit({"decision": "stop"})
        return 0

    todo_path = os.path.join(repo_root, "TODO.md")
    if not os.path.isfile(todo_path):
        emit({"decision": "stop"})
        return 0

    try:
        with open(todo_path, "rb") as f:
            todo_bytes = f.read()
        todo_text = todo_bytes.decode("utf-8", errors="replace")
    except Exception:
        emit({"decision": "stop"})
        return 0

    open_items = UNCHECKED_RE.findall(todo_text)
    if not open_items:
        emit({"decision": "stop"})
        return 0

    git_head = git_bytes(repo_root, ["rev-parse", "HEAD"])
    git_stat = git_bytes(repo_root, ["status", "--porcelain"])
    fp = hashlib.sha256(todo_bytes + b"\0" + git_head + b"\0" + git_stat).hexdigest()

    artifact_dir = str(hook_input.get("artifactDirectoryPath", "")).strip()
    if artifact_dir:
        state_path = os.path.join(
            artifact_dir, "scratch", ".todo_stop_hook_state.json"
        )
    else:
        state_path = "/tmp/.ember_todo_stop_hook_state.json"

    conv_id = str(hook_input.get("conversationId") or "default")
    state: dict = {}
    try:
        if os.path.isfile(state_path):
            with open(state_path, "r", encoding="utf-8") as f:
                loaded = json.load(f)
                if isinstance(loaded, dict):
                    state = loaded
    except Exception:
        state = {}

    if hook_input.get("continuationActive") is True and state.get(conv_id) == fp:
        emit({"decision": "stop"})
        return 0

    state[conv_id] = fp
    try:
        os.makedirs(os.path.dirname(state_path), exist_ok=True)
        with open(state_path, "w", encoding="utf-8") as f:
            json.dump(state, f, ensure_ascii=True, indent=2)
    except Exception:
        pass

    first_item = re.sub(r"[*`]", "", open_items[0]).strip()
    if len(first_item) > 140:
        first_item = first_item[:137] + "..."

    reason = (
        f"Outstanding TODOs remain in TODO.md ({len(open_items)} open). "
        f"Next: {first_item}. Pick up and implement the next open TODO on a "
        "clean branch, verify end-to-end, and mark it [x] in TODO.md (or "
        "stop without edits if blocked)."
    )
    emit({"decision": "continue", "reason": reason})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
