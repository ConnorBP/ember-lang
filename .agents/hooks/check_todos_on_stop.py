#!/usr/bin/env python3
"""Antigravity Stop hook: auto-continue when unchecked items remain in TODO.md or docs/ROADMAP.md."""

import hashlib
import json
import os
import re
import subprocess
import sys

UNCHECKED_RE = re.compile(r"^\s*- \[ \] (.+)$")
FENCE_RE = re.compile(r"^\s*```")

TRACKED_FILES = (
    "TODO.md",
    os.path.join("docs", "ROADMAP.md"),
)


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


def extract_unchecked(text: str) -> list[str]:
    """Return unchecked '- [ ] ...' items outside fenced code blocks."""
    items: list[str] = []
    in_fence = False
    for line in text.splitlines():
        if FENCE_RE.match(line):
            in_fence = not in_fence
            continue
        if in_fence:
            continue
        m = UNCHECKED_RE.match(line)
        if m:
            items.append(m.group(1))
    return items


def has_non_timer_bg_task(transcript_path: str) -> bool:
    """Return True if transcript shows a running non-schedule background task.

    A recurring `schedule` timer keeps `fullyIdle` false even when the agent is
    completely idle on real work. Only block the Stop hook when a real task
    (run_command / run_workflow / invoke_subagent) appears unfinished.
    """
    if not transcript_path or not os.path.isfile(transcript_path):
        return False
    launched: dict[str, str] = {}
    finished: set[str] = set()
    last_tool_is_timer = False
    try:
        with open(transcript_path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                if '"name":"schedule"' in line or '"name": "schedule"' in line or '"toolName":"schedule"' in line or '"toolName": "schedule"' in line:
                    last_tool_is_timer = True
                elif '"name":"run_command"' in line or '"name": "run_command"' in line or '"name":"invoke_subagent"' in line or '"name": "invoke_subagent"' in line or '"name":"run_workflow"' in line or '"name": "run_workflow"' in line:
                    last_tool_is_timer = False
                m_start = re.findall(r'task id:\s*"?([A-Za-z0-9_/-]+task-\d+)"?', line)
                if m_start:
                    is_timer = last_tool_is_timer or "Timer:" in line or "Cron:" in line
                    kind = "schedule" if is_timer else "work"
                    for tid in m_start:
                        launched[tid] = kind
                m_done = re.findall(r'sender=([A-Za-z0-9_/-]+task-\d+)', line)
                for tid in m_done:
                    finished.add(tid)
                m_cancel = re.findall(r'Task "([A-Za-z0-9_/-]+task-\d+)" cancelled', line)
                for tid in m_cancel:
                    finished.add(tid)
                m_killed = re.findall(r'([A-Za-z0-9_/-]+task-\d+)" was canceled', line)
                for tid in m_killed:
                    finished.add(tid)
    except Exception:
        return False
    return any(kind != "schedule" and tid not in finished for tid, kind in launched.items())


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
        if has_non_timer_bg_task(str(hook_input.get("transcriptPath", ""))):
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
    if exec_num >= 50:
        emit({"decision": "stop"})
        return 0

    repo_root = os.path.dirname(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    )
    if os.path.exists(os.path.join(repo_root, ".agents", "PAUSE_TODOS")):
        emit({"decision": "stop"})
        return 0

    open_entries: list[tuple[str, str]] = []
    counts_by_file: list[tuple[str, int]] = []
    fp_parts: list[bytes] = []

    for rel_path in TRACKED_FILES:
        abs_path = os.path.join(repo_root, rel_path)
        if not os.path.isfile(abs_path):
            continue
        try:
            with open(abs_path, "rb") as f:
                raw = f.read()
            text = raw.decode("utf-8", errors="replace")
        except Exception:
            continue
        fp_parts.append(rel_path.encode("utf-8") + b"\0" + raw)
        items = extract_unchecked(text)
        if items:
            counts_by_file.append((rel_path, len(items)))
            for item in items:
                open_entries.append((rel_path, item))

    if not open_entries:
        emit({"decision": "stop"})
        return 0

    git_head = git_bytes(repo_root, ["rev-parse", "HEAD"])
    git_stat = git_bytes(repo_root, ["status", "--porcelain"])
    git_refs = git_bytes(repo_root, ["for-each-ref", "--format=%(refname) %(objectname)", "refs/heads", "refs/remotes/origin/master"])
    fp_parts.extend([git_head, git_stat, git_refs])
    fp = hashlib.sha256(b"\0".join(fp_parts)).hexdigest()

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

    first_file, first_raw = open_entries[0]
    first_item = re.sub(r"[*`]", "", first_raw).strip()
    if len(first_item) > 140:
        first_item = first_item[:137] + "..."

    summary = ", ".join(f"{path} ({n} open)" for path, n in counts_by_file)
    reason = (
        f"Outstanding work remains in {summary}. "
        f"Next ({first_file}): {first_item}. Pick up and implement the next open "
        f"item on a clean branch, verify end-to-end, and mark it [x] in "
        f"{first_file} (or stop without edits if blocked)."
    )
    emit({"decision": "continue", "reason": reason})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
