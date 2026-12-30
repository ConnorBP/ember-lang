#!/usr/bin/env python3
"""Poll GitHub Actions CI checks for one or more PRs until completion or failure.

Usage:
    python3 tools/ci/wait_pr_ci.py 180 210 [--interval 60] [--max-minutes 120] [--fail-fast]

Exit codes:
    0  All specified PRs are green (or already merged/closed).
    1  One or more PRs have failing/cancelled checks (with --fail-fast, exits as
       soon as the first failure appears; otherwise waits for all jobs to settle).
    2  Usage error or timeout waiting for CI to finish.
"""

import argparse
import json
import subprocess
import sys
import time


IGNORE_PENDING = {"guardrails/scan"}
OK_CONCLUSIONS = {"SUCCESS", "SKIPPED", "NEUTRAL"}


def fetch_pr(num: int) -> dict:
    cmd = [
        "gh", "pr", "view", str(num),
        "--json", "number,state,headRefOid,mergeable,mergeStateStatus,statusCheckRollup",
    ]
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"gh pr view {num} failed: {res.stderr.strip()}")
    return json.loads(res.stdout)


def summarize(pr: dict) -> dict:
    ok = fail = in_prog = queued = 0
    fails = []
    for c in pr.get("statusCheckRollup") or []:
        name = c.get("name") or c.get("context") or "?"
        st = c.get("status")
        conc = c.get("conclusion") or c.get("state") or ""
        if name in IGNORE_PENDING and st is None and not conc:
            continue
        if st == "COMPLETED" or conc in ("SUCCESS", "FAILURE", "CANCELLED", "SKIPPED", "NEUTRAL", "ERROR", "TIMED_OUT"):
            if conc in OK_CONCLUSIONS:
                ok += 1
            else:
                fail += 1
                url = c.get("detailsUrl") or c.get("targetUrl") or ""
                fails.append((name, conc, url))
        elif st == "IN_PROGRESS":
            in_prog += 1
        else:
            queued += 1
    return {
        "number": pr["number"],
        "state": pr.get("state", "OPEN"),
        "sha": (pr.get("headRefOid") or "")[:8],
        "full_sha": pr.get("headRefOid") or "",
        "mergeable": pr.get("mergeable"),
        "ok": ok,
        "fail": fail,
        "in_prog": in_prog,
        "queued": queued,
        "fails": fails,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Wait for GitHub PR CI checks to finish.")
    ap.add_argument("prs", nargs="+", type=int, help="PR numbers to watch")
    ap.add_argument("--interval", type=int, default=60, help="Poll interval in seconds (default: 60)")
    ap.add_argument("--max-minutes", type=int, default=120, help="Max wait minutes (default: 120)")
    ap.add_argument("--fail-fast", action="store_true", help="Exit 1 on first failure without waiting for remaining jobs")
    args = ap.parse_args()

    if args.interval < 10 or args.max_minutes < 1:
        print("error: --interval must be >= 10 and --max-minutes >= 1", file=sys.stderr)
        return 2

    deadline = time.monotonic() + args.max_minutes * 60
    last_line = ""
    while True:
        summaries = []
        any_error = False
        for n in args.prs:
            try:
                summaries.append(summarize(fetch_pr(n)))
            except Exception as e:
                print(f"[wait_pr_ci] warning: {e}", file=sys.stderr, flush=True)
                any_error = True

        parts = []
        all_done = not any_error
        any_fail = False
        for s in summaries:
            if s["state"] != "OPEN":
                parts.append(f"#{s['number']}:{s['state']}")
                continue
            parts.append(
                f"#{s['number']}({s['sha']}) ok={s['ok']} fail={s['fail']} run={s['in_prog']} q={s['queued']}"
            )
            if s["fail"] > 0:
                any_fail = True
            if s["in_prog"] > 0 or s["queued"] > 0:
                all_done = False

        line = " | ".join(parts)
        if line != last_line:
            ts = time.strftime("%H:%M:%SZ", time.gmtime())
            print(f"[{ts}] {line}", flush=True)
            last_line = line

        if args.fail_fast and any_fail:
            for s in summaries:
                for name, conc, url in s["fails"]:
                    print(f"FAIL #{s['number']}: {name}={conc} {url}", flush=True)
            return 1

        if all_done:
            if any_fail:
                for s in summaries:
                    for name, conc, url in s["fails"]:
                        print(f"FAIL #{s['number']}: {name}={conc} {url}", flush=True)
                return 1
            for s in summaries:
                if s["state"] == "OPEN":
                    print(f"READY #{s['number']} {s['full_sha']} mergeable={s['mergeable']}", flush=True)
            return 0

        if time.monotonic() >= deadline:
            print("TIMEOUT waiting for PR CI", file=sys.stderr, flush=True)
            return 2

        time.sleep(args.interval)


if __name__ == "__main__":
    raise SystemExit(main())
