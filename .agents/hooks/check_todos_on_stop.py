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
    completely idle on real work. Only let the Stop hook pause when a real work
    task (such as `tools/ci/wait_pr_ci.py`, a build/test run, or a subagent)
    is still running.
    """
    if not transcript_path or not os.path.isfile(transcript_path):
        return False
    launched: dict[str, str] = {}
    finished: set[str] = set()
    step_tool: dict[int, str] = {}
    try:
        with open(transcript_path, "r", encoding="utf-8", errors="replace") as f:
            for line in f:
                try:
                    obj = json.loads(line)
                except Exception:
                    continue
                if obj.get("type") == "PLANNER_RESPONSE" and isinstance(obj.get("tool_calls"), list):
                    p_idx = obj.get("step_index")
                    if isinstance(p_idx, int):
                        for offset, tc in enumerate(obj["tool_calls"], 1):
                            if isinstance(tc, dict) and tc.get("name"):
                                step_tool[p_idx + offset] = str(tc["name"])
                    continue
                content = str(obj.get("content") or "")
                s_idx = obj.get("step_index")
                m_start = re.findall(r'task id:\s*"?([A-Za-z0-9_/-]+task-\d+)"?', content)
                if m_start:
                    tname = step_tool.get(s_idx, "") if isinstance(s_idx, int) else ""
                    if tname == "schedule":
                        kind = "schedule"
                    elif tname in ("run_command", "run_workflow", "invoke_subagent"):
                        kind = "work"
                    else:
                        kind = "schedule" if ("Timer:" in content or "Cron:" in content) else "work"
                    for tid in m_start:
                        launched[tid] = kind
                # Also learn exact toolName from `manage_task` list JSON snapshots.
                for m_obj in re.finditer(r'\{"taskId":"([^"]+)"[^}]*"toolName":"([^"]+)"', content):
                    tid, tn = m_obj.group(1), m_obj.group(2)
                    launched[tid] = "schedule" if tn == "schedule" else "work"
                if "Background command is still running after" not in content:
                    for tid in re.findall(r'sender=([A-Za-z0-9_/-]+task-\d+)', content):
                        finished.add(tid)
                for tid in re.findall(r'Task "([A-Za-z0-9_/-]+task-\d+)" cancelled', content):
                    finished.add(tid)
                for tid in re.findall(r'([A-Za-z0-9_/-]+task-\d+)" was canceled', content):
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
        f"{first_file} (or stop without edits if blocked). "
        f"When waiting on GitHub Actions CI, run `python3 tools/ci/wait_pr_ci.py <PR...>` "
        f"in the background instead of scheduling repeated prompt timers."
    )
    emit({"decision": "continue", "reason": reason})
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
