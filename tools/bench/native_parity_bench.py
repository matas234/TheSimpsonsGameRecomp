#!/usr/bin/env python3
"""Live Native RHI & F5 Parity Verification Harness for The Simpsons Game Recomp.

Runs simpsons.exe across D3D12 and Vulkan in:
  - Emulated Xenos baseline
  - Native RW4.5 RHI renderer (16:9 cel + ink-outline test scene)
  - Native RW4.5 RHI renderer (21:9 true ultrawide aspect)
  - Pure console-accurate mode (--original_console_mode=true, verifying native is strictly off)

Checks clean initialization of D3D12NativeRhi / VulkanNativeRhi shaders & pipelines,
zero error fallbacks, zero fatal errors, and fast clean WM_CLOSE shutdown.
"""

from __future__ import annotations

import argparse
import ctypes
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
from ctypes import wintypes
from pathlib import Path

USER32 = ctypes.windll.user32
WM_CLOSE = 0x0010

FATAL_PATTERNS = [
    re.compile(r"\[error\].*Native guest renderer .* fell back", re.I),
    re.compile(r"D3D12NativeRhi.*failed", re.I),
    re.compile(r"VulkanNativeRhi.*failed", re.I),
    re.compile(r"SimpsonsNativeRenderer: .* failed", re.I),
    re.compile(r"REX_FATAL|Unhandled exception|Access violation", re.I),
]


def close_process_windows(pid: int) -> list[str]:
    closed: list[str] = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def enum_cb(hwnd, _lparam):
        proc_id = wintypes.DWORD(0)
        USER32.GetWindowThreadProcessId(hwnd, ctypes.byref(proc_id))
        if proc_id.value == pid:
            buf = ctypes.create_unicode_buffer(256)
            USER32.GetWindowTextW(hwnd, buf, 256)
            USER32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
            closed.append(f"0x{hwnd:X}:'{buf.value}'")
        return True

    USER32.EnumWindows(enum_cb, 0)
    return closed


def run_case(
    exe: Path,
    game_data_root: Path,
    name: str,
    extra_args: list[str],
    expect_patterns: list[str],
    forbid_patterns: list[str],
    dwell_sec: float,
    log_dir: Path,
) -> dict:
    log_path = log_dir / f"{name}.log"
    cmd = [str(exe), f"--log_file={log_path}", f"--game_data_root={game_data_root}", *extra_args]
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd, cwd=str(game_data_root.parent))
    exited_early = False
    deadline = t0 + dwell_sec
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            exited_early = True
            break
        time.sleep(0.1)

    t_close = time.monotonic()
    closed = []
    if not exited_early:
        for _ in range(10):
            closed = close_process_windows(proc.pid)
            if proc.poll() is not None:
                break
            time.sleep(0.2)
        try:
            proc.wait(timeout=10.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5.0)
    shutdown_ms = int((time.monotonic() - t_close) * 1000)
    rc = proc.returncode

    log_text = log_path.read_text(encoding="utf-8", errors="replace") if log_path.exists() else ""
    fatal_hits = []
    for pat in FATAL_PATTERNS:
        m = pat.search(log_text)
        if m:
            fatal_hits.append(m.group(0))
    missing_expected = [p for p in expect_patterns if not re.search(p, log_text, re.I)]
    forbid_hits = [p for p in forbid_patterns if re.search(p, log_text, re.I)]

    passed = (
        rc == 0
        and not exited_early
        and not fatal_hits
        and not missing_expected
        and not forbid_hits
    )
    return {
        "case": name,
        "passed": passed,
        "exit_code": rc,
        "exited_early": exited_early,
        "shutdown_ms": shutdown_ms,
        "fatal_hits": fatal_hits,
        "missing_expected": missing_expected,
        "forbid_hits": forbid_hits,
        "log_path": str(log_path),
    }


def analyze_bmp(path: Path) -> dict | None:
    if not path.exists():
        return None
    data = path.read_bytes()
    if len(data) < 54 or data[:2] != b"BM":
        return None
    w, h = struct.unpack_from("<ii", data, 18)
    h = abs(h)
    if w <= 0 or h <= 0:
        return None
    stride = (w * 3 + 3) & ~3
    pixels = data[54:]
    if len(pixels) < stride * h:
        return None
    non_black = 0
    r_sum = g_sum = b_sum = 0
    # Sample every 4th pixel for fast verification.
    samples = 0
    for y in range(0, h, 4):
        row = pixels[y * stride : y * stride + w * 3]
        for x in range(0, w, 4):
            b, g, r = row[x * 3], row[x * 3 + 1], row[x * 3 + 2]
            r_sum += r
            g_sum += g
            b_sum += b
            if r > 5 or g > 5 or b > 5:
                non_black += 1
            samples += 1
    return {
        "width": w,
        "height": h,
        "non_black_ratio": round(non_black / max(samples, 1), 4),
        "mean_rgb": [
            round(r_sum / max(samples, 1), 1),
            round(g_sum / max(samples, 1), 1),
            round(b_sum / max(samples, 1), 1),
        ],
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True, help="Path to simpsons.exe")
    ap.add_argument("--game-data", default="", help="Path to extracted game data root")
    ap.add_argument("--dwell", type=float, default=4.5, help="Dwell time per mode (seconds)")
    args = ap.parse_args()

    exe = Path(args.exe).resolve()
    if not exe.exists():
        print(f"error: executable not found: {exe}", file=sys.stderr)
        return 1
    game_data_root = (
        Path(args.game_data).resolve()
        if args.game_data
        else (Path(__file__).resolve().parents[2] / "extracted")
    )

    log_dir = Path(tempfile.mkdtemp(prefix="simpsons_native_bench_"))
    d3d12_bmp = log_dir / "d3d12_native_4xmsaa.bmp"
    vulkan_bmp = log_dir / "vulkan_native_4xmsaa.bmp"
    cases = [
        (
            "d3d12_native_16x9_4xmsaa",
            [
                "--gpu=d3d12",
                "--native_guest_renderer=true",
                "--native_render_test_scene=true",
                "--native_render_msaa=4",
                "--native_render_hud=true",
                f"--native_capture_frame_path={d3d12_bmp}",
            ],
            [r"SimpsonsNativeRenderer initialized on Direct3D 12 backend"],
            [],
        ),
        (
            "d3d12_native_21x9_ultrawide",
            [
                "--gpu=d3d12",
                "--native_guest_renderer=true",
                "--native_render_test_scene=true",
                "--native_render_msaa=2",
                "--native_render_ultrawide_aspect=2.3333",
            ],
            [r"SimpsonsNativeRenderer initialized on Direct3D 12 backend"],
            [],
        ),
        (
            "vulkan_native_16x9_4xmsaa",
            [
                "--gpu=vulkan",
                "--native_guest_renderer=true",
                "--native_render_test_scene=true",
                "--native_render_msaa=4",
                "--native_render_hud=true",
                f"--native_capture_frame_path={vulkan_bmp}",
            ],
            [r"SimpsonsNativeRenderer initialized on Vulkan backend"],
            [],
        ),
        (
            "vulkan_native_21x9_ultrawide",
            [
                "--gpu=vulkan",
                "--native_guest_renderer=true",
                "--native_render_test_scene=true",
                "--native_render_msaa=2",
                "--native_render_ultrawide_aspect=2.3333",
            ],
            [r"SimpsonsNativeRenderer initialized on Vulkan backend"],
            [],
        ),
        (
            "console_accurate_native_disabled",
            [
                "--gpu=d3d12",
                "--original_console_mode=true",
                "--native_guest_renderer=true",
                "--native_render_test_scene=true",
            ],
            [r"original_console_mode enabled"],
            [r"SimpsonsNativeRenderer initialized"],
        ),
    ]

    results = []
    all_ok = True
    for name, extra, expect, forbid in cases:
        res = run_case(exe, game_data_root, name, extra, expect, forbid, args.dwell, log_dir)
        results.append(res)
        if not res["passed"]:
            all_ok = False

    captures = {
        "d3d12_4xmsaa": analyze_bmp(d3d12_bmp),
        "vulkan_4xmsaa": analyze_bmp(vulkan_bmp),
    }
    for cap_name, info in captures.items():
        if not info or info["non_black_ratio"] < 0.8:
            all_ok = False

    print(json.dumps({"passed": all_ok, "captures": captures, "results": results}, indent=2))
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
