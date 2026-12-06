#!/usr/bin/env python3
"""Native Windows boot, console-mode, stub-telemetry, and clean-shutdown smoke check.

Launches a compiled simpsons executable in an isolated log/report directory with
`--shutdown_watchdog_seconds=0`, verifies:
  1. Boots without crashes, REX_FATAL, InvalidFunction, or unhandled exceptions.
  2. Renders frames for the configured dwell duration.
  3. Exits cleanly with code 0 when sent WM_CLOSE (proving cooperative shutdown
     without the watchdog).
  4. Captures the T7 kernel stub telemetry report via `--kernel_stub_report`.

Optionally tests both normal mode and `--original_console_mode=true`.
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wintypes
import json
import pathlib
import subprocess
import sys
import tempfile
import time


WM_CLOSE = 0x0010

FATAL_LOG_MARKERS = (
    "REX_FATAL",
    "InvalidFunction",
    "Unhandled exception",
    "Shutdown watchdog",
    "Aborting",
)


def post_wm_close_to_pid(pid: int) -> list[str]:
    if sys.platform != "win32":
        return []
    user32 = ctypes.windll.user32
    enum_proc_t = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    closed: list[str] = []

    def callback(hwnd: int, _lparam: int) -> bool:
        proc_id = wintypes.DWORD(0)
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(proc_id))
        if proc_id.value == pid and user32.IsWindowVisible(hwnd):
            buf = ctypes.create_unicode_buffer(256)
            user32.GetWindowTextW(hwnd, buf, 256)
            user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
            closed.append(f"0x{hwnd:X}:'{buf.value}'")
        return True

    user32.EnumWindows(enum_proc_t(callback), 0)
    return closed


def run_mode(
    exe: pathlib.Path,
    game_data_root: pathlib.Path,
    out_dir: pathlib.Path,
    label: str,
    extra_args: list[str],
    dwell_seconds: float,
    shutdown_timeout: float,
) -> dict:
    log_path = out_dir / f"{label}.log"
    stub_path = out_dir / f"{label}_stubs.json"
    for p in (log_path, stub_path):
        if p.exists():
            p.unlink()

    cmd = [
        str(exe),
        "--game_data_root",
        str(game_data_root),
        "--log_file",
        str(log_path),
        "--shutdown_watchdog_seconds=0",
        f"--kernel_stub_report={stub_path}",
        *extra_args,
    ]
    proc = subprocess.Popen(cmd, cwd=str(exe.parent))
    start = time.monotonic()
    exited_early = False
    while time.monotonic() - start < dwell_seconds:
        if proc.poll() is not None:
            exited_early = True
            break
        time.sleep(0.2)

    closed_windows: list[str] = []
    shutdown_ms = -1
    if not exited_early:
        closed_windows = post_wm_close_to_pid(proc.pid)
        t0 = time.monotonic()
        try:
            proc.wait(timeout=shutdown_timeout)
            shutdown_ms = int((time.monotonic() - t0) * 1000)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
            shutdown_ms = -1

    log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
    fatal_hits = [m for m in FATAL_LOG_MARKERS if m in log_text]
    stub_report = (
        json.loads(stub_path.read_text(encoding="utf-8")) if stub_path.exists() else None
    )

    passed = (
        not exited_early
        and proc.returncode == 0
        and shutdown_ms >= 0
        and not fatal_hits
        and "GPU system initialized" in log_text
    )
    if "--original_console_mode=true" in extra_args:
        passed = passed and ("original_console_mode enabled" in log_text)

    return {
        "mode": label,
        "passed": passed,
        "exit_code": proc.returncode,
        "exited_early": exited_early,
        "shutdown_ms": shutdown_ms,
        "closed_windows": closed_windows,
        "fatal_hits": fatal_hits,
        "stub_report": stub_report,
        "log_path": str(log_path),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Windows boot, console-mode & shutdown smoke check")
    repo = pathlib.Path(__file__).resolve().parents[2]
    parser.add_argument(
        "--exe",
        type=pathlib.Path,
        default=repo / "simpsons" / "out" / "build" / "win-amd64-relwithdebinfo" / "simpsons.exe",
    )
    parser.add_argument("--game-data", type=pathlib.Path, default=repo / "extracted")
    parser.add_argument("--dwell", type=float, default=6.0)
    parser.add_argument("--shutdown-timeout", type=float, default=8.0)
    parser.add_argument("--out-dir", type=pathlib.Path, default=None)
    parser.add_argument("--console-only", action="store_true")
    parser.add_argument(
        "--backends",
        default="",
        help="Optional comma-separated GPU backends to test (e.g. vulkan,d3d12,d3d11)",
    )
    parser.add_argument(
        "--d3d12-422-fallback",
        action="store_true",
        help="Also run D3D12 with --d3d12_force_422_rgba8_fallback=true",
    )
    parser.add_argument(
        "--cycles",
        type=int,
        default=1,
        help="Number of repeated boot->WM_CLOSE cycles per mode (T7 shutdown stress)",
    )
    args = parser.parse_args()

    if sys.platform != "win32":
        print("windows_smoke_check.py is Windows-only; skipping on", sys.platform)
        return 0
    if not args.exe.is_file():
        print(f"ERROR: executable not found: {args.exe}", file=sys.stderr)
        return 2
    if not args.game_data.is_dir():
        print(f"ERROR: game data directory not found: {args.game_data}", file=sys.stderr)
        return 2

    out_dir = args.out_dir or pathlib.Path(tempfile.mkdtemp(prefix="simpsons_smoke_"))
    out_dir.mkdir(parents=True, exist_ok=True)

    modes: list[tuple[str, list[str]]] = []
    backends = [b.strip() for b in args.backends.split(",") if b.strip()]
    if backends:
        for backend in backends:
            modes.append((f"backend_{backend}", [f"--gpu={backend}"]))
        if args.d3d12_422_fallback:
            modes.append(
                (
                    "backend_d3d12_422_fallback",
                    ["--gpu=d3d12", "--d3d12_force_422_rgba8_fallback=true"],
                )
            )
    if not args.console_only and not backends:
        modes.append(("normal", []))
    if not backends or args.console_only:
        modes.append(("console_accurate", ["--original_console_mode=true"]))

    results = []
    all_ok = True
    for cycle in range(1, max(1, args.cycles) + 1):
        for label, extra in modes:
            run_label = f"{label}_c{cycle}" if args.cycles > 1 else label
            res = run_mode(
                args.exe.resolve(),
                args.game_data.resolve(),
                out_dir,
                run_label,
                extra,
                args.dwell,
                args.shutdown_timeout,
            )
            results.append(res)
            all_ok = all_ok and res["passed"]

    print(json.dumps({"passed": all_ok, "results": results}, indent=2))
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
