#!/usr/bin/env python3
"""Optional TestBench test-run reporter for the mibicc test suite.

Usage (from test.sh, only when TESTBENCH_URL is set):
    python3 testbench_report.py init          # start a batch, print its id
    python3 testbench_report.py pass NAME MS  # report one passed case
    python3 testbench_report.py fail NAME MS EXPECTED ACTUAL
    python3 testbench_report.py flush         # send the batch, clear state

Design notes:
- Pure stdlib; no third-party packages.
- BEST-EFFORT by design: every network/IO failure is swallowed (exit 0)
  so reporting can never break or slow down `make test`.
- Only `failed`/`error` cases are sent to TestBench (each enqueues a
  `test.failed` alert there); passes are counted locally and sent as ONE
  summary record at flush time, keeping API volume tiny.
- State lives in .testbench-batch.json next to this script; the batch id
  is derived from the git commit so re-runs of the same commit are
  idempotent-server-side only if the caller passes keys (we don't —
  each flush is a fresh run, which is what we want).
"""

from __future__ import annotations

import json
import os
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
STATE_PATH = HERE / ".testbench-batch.json"
SUITE = "mibicc:test.sh"


def _settings() -> tuple[str, str, str] | None:
    base = os.environ.get("TESTBENCH_URL", "").strip().rstrip("/")
    token = os.environ.get("TESTBENCH_INGEST_TOKEN", "").strip()
    if not base or not token:
        return None
    commit = os.environ.get("TESTBENCH_COMMIT_SHA", "").strip()
    if not commit:
        try:
            commit = subprocess.run(
                ["git", "rev-parse", "HEAD"],
                cwd=HERE, capture_output=True, text=True, timeout=5,
            ).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            commit = ""
    return base, token, commit


def _load_state() -> dict:
    try:
        return json.loads(STATE_PATH.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return {}


def _save_state(state: dict) -> None:
    try:
        STATE_PATH.write_text(json.dumps(state), encoding="utf-8")
    except OSError:
        pass


def _post(base: str, token: str, payload: dict) -> None:
    req = urllib.request.Request(
        f"{base}/v1/test-runs",
        data=json.dumps(payload).encode("utf-8"),
        headers={
            "Content-Type": "application/json",
            "X-Ingest-Token": token,
        },
        method="POST",
    )
    try:
        with urllib.request.urlopen(req, timeout=10) as resp:  # noqa: S310 -- operator-set TESTBENCH_URL
            resp.read()
    except (OSError, urllib.error.URLError):
        pass  # best-effort: reporting must never break the suite


def _record(status: str, name: str, duration_ms: str, message: str = "") -> None:
    cfg = _settings()
    if not cfg:
        return
    base, token, commit = cfg
    state = _load_state()
    try:
        ms = max(0, int(duration_ms))
    except ValueError:
        ms = 0
    if status == "passed":
        state["passed"] = int(state.get("passed", 0)) + 1
        state["passed_ms"] = int(state.get("passed_ms", 0)) + ms
        _save_state(state)
        return
    _post(base, token, {
        "project_slug": "mibicc",
        "suite": SUITE,
        "test_name": name,
        "status": status,
        "duration_ms": ms,
        "commit_sha": commit,
        "ci_url": os.environ.get("TESTBENCH_CI_URL", ""),
        "message": message,
    })


def main(argv: list[str]) -> int:
    if not argv:
        return 0
    cmd = argv[0]
    if cmd == "init":
        _save_state({"started_at": time.time(), "passed": 0, "passed_ms": 0})
    elif cmd == "pass":
        _record("passed", argv[1] if len(argv) > 1 else "case", argv[2] if len(argv) > 2 else "0")
    elif cmd == "fail":
        name = argv[1] if len(argv) > 1 else "case"
        ms = argv[2] if len(argv) > 2 else "0"
        expected = argv[3] if len(argv) > 3 else "?"
        actual = argv[4] if len(argv) > 4 else "?"
        _record("failed", name, ms, f"expected {expected}, got {actual}")
    elif cmd == "flush":
        cfg = _settings()
        state = _load_state()
        if cfg and int(state.get("passed", 0)) > 0:
            base, token, commit = cfg
            passed = int(state["passed"])
            avg_ms = int(state.get("passed_ms", 0)) // max(1, passed)
            _post(base, token, {
                "project_slug": "mibicc",
                "suite": SUITE,
                "test_name": f"{passed} passed (summary)",
                "status": "passed",
                "duration_ms": avg_ms,
                "commit_sha": commit,
                "ci_url": os.environ.get("TESTBENCH_CI_URL", ""),
                "message": f"{passed} passed cases, avg {avg_ms}ms each",
            })
        try:
            STATE_PATH.unlink()
        except OSError:
            pass
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
