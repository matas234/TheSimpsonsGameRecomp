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
import math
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
    cmd = [
        str(exe),
        f"--log_file={log_path}",
        f"--game_data_root={game_data_root}",
        "--resolution_scale=1",
        "--mnk_mode=false",
        *extra_args,
    ]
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


def load_rgb_image(path: Path) -> tuple[int, int, bytes] | None:
    """Load 24-bit BMP (bottom-up BGR) or binary P6 PPM (top-down RGB) -> (w, h, top-down RGB)."""
    if not path.exists():
        return None
    data = path.read_bytes()
    if len(data) >= 54 and data[:2] == b"BM":
        w, h_raw = struct.unpack_from("<ii", data, 18)
        top_down = h_raw < 0
        h = abs(h_raw)
        if w <= 0 or h <= 0:
            return None
        stride = (w * 3 + 3) & ~3
        pixels = data[54:]
        if len(pixels) < stride * h:
            return None
        out = bytearray(w * h * 3)
        for y in range(h):
            src_y = y if top_down else (h - 1 - y)
            row = pixels[src_y * stride : src_y * stride + w * 3]
            dst_off = y * w * 3
            # BGR -> RGB via slice assignment (fast in CPython)
            out[dst_off : dst_off + w * 3 : 3] = row[2::3]
            out[dst_off + 1 : dst_off + w * 3 : 3] = row[1::3]
            out[dst_off + 2 : dst_off + w * 3 : 3] = row[0::3]
        return w, h, bytes(out)
    if data[:2] == b"P6":
        nl = 0
        idx = 0
        while nl < 3 and idx < min(64, len(data)):
            if data[idx] == 10:
                nl += 1
            idx += 1
        hdr = data[:idx].decode("ascii", errors="ignore").split()
        if len(hdr) < 4:
            return None
        w, h = int(hdr[1]), int(hdr[2])
        rgb = data[idx : idx + w * h * 3]
        if len(rgb) < w * h * 3:
            return None
        return w, h, rgb
    return None


def compute_image_parity(path_a: Path, path_b: Path) -> dict | None:
    """Compute windowed SSIM, PSNR, and MAE (on 2x-subsampled luma/RGB for speed)."""
    img_a = load_rgb_image(path_a)
    img_b = load_rgb_image(path_b)
    if not img_a or not img_b:
        return None
    wa, ha, ra = img_a
    wb, hb, rb = img_b
    w, h = min(wa, wb), min(ha, hb)
    if w < 16 or h < 16:
        return None

    step = 2
    sw, sh = w // step, h // step
    lum_a = [0.0] * (sw * sh)
    lum_b = [0.0] * (sw * sh)
    sum_abs = 0.0
    sum_sq = 0.0
    n = sw * sh
    for sy in range(sh):
        y = sy * step
        oa = y * wa * 3
        ob = y * wb * 3
        row_off = sy * sw
        for sx in range(sw):
            x3 = sx * step * 3
            r1, g1, b1 = ra[oa + x3], ra[oa + x3 + 1], ra[oa + x3 + 2]
            r2, g2, b2 = rb[ob + x3], rb[ob + x3 + 1], rb[ob + x3 + 2]
            dr, dg, db = abs(r1 - r2), abs(g1 - g2), abs(b1 - b2)
            sum_abs += (dr + dg + db) / 3.0
            sum_sq += (dr * dr + dg * dg + db * db) / 3.0
            lum_a[row_off + sx] = 0.299 * r1 + 0.587 * g1 + 0.114 * b1
            lum_b[row_off + sx] = 0.299 * r2 + 0.587 * g2 + 0.114 * b2

    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    ssim_sum = 0.0
    blocks = 0
    for by in range(0, sh - 7, 8):
        for bx in range(0, sw - 7, 8):
            ma = mb = 0.0
            for dy in range(8):
                base = (by + dy) * sw + bx
                for dx in range(8):
                    ma += lum_a[base + dx]
                    mb += lum_b[base + dx]
            ma /= 64.0
            mb /= 64.0
            va = vb = cov = 0.0
            for dy in range(8):
                base = (by + dy) * sw + bx
                for dx in range(8):
                    da = lum_a[base + dx] - ma
                    db2 = lum_b[base + dx] - mb
                    va += da * da
                    vb += db2 * db2
                    cov += da * db2
            va /= 63.0
            vb /= 63.0
            cov /= 63.0
            ssim_sum += ((2.0 * ma * mb + c1) * (2.0 * cov + c2)) / (
                (ma * ma + mb * mb + c1) * (va + vb + c2)
            )
            blocks += 1

    mae = sum_abs / max(n, 1)
    mse = sum_sq / max(n, 1)
    psnr = 10.0 * math.log10((255.0 * 255.0) / mse) if mse > 1e-9 else 99.9
    return {
        "width": w,
        "height": h,
        "ssim": round(ssim_sum / max(blocks, 1), 4),
        "psnr_db": round(psnr, 2),
        "mae": round(mae, 2),
    }


def run_emulated_xenos_3d_case(
    exe: Path,
    game_data_root: Path,
    level: str,
    log_dir: Path,
    settle_sec: float = 17.0,
) -> dict:
    """Capture ground-truth Emulated Xenos (original Xbox 360 shaders) for SSIM comparison."""
    name = f"emulated_xenos_{level.lower()}"
    log_path = log_dir / f"{name}.log"
    inj_path = log_dir / f"{name}_inject.txt"
    prefix = log_dir / f"{name}_trace"
    cmd = [
        str(exe),
        f"--log_file={log_path}",
        f"--game_data_root={game_data_root}",
        "--gpu=d3d12",
        "--resolution_scale=1",
        "--mnk_mode=false",
        "--native_guest_renderer=false",
        f"--trace_gpu_prefix={prefix}",
        f"--quick_launch_level={level}",
        f"--input_inject_file={inj_path}",
    ]
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd, cwd=str(game_data_root.parent))
    press_schedule = [(7.0, "START 0.25\n"), (10.5, "A 0.25\n"), (13.0, "A 0.25\n"), (15.5, "A 0.25\n")]
    sent = [False] * len(press_schedule)
    exited_early = False
    shot_requested = False
    shot_ppm = Path(f"{prefix}_shot_0.ppm")
    deadline = 15.5 + settle_sec + 5.0
    while time.monotonic() - t0 < deadline:
        elapsed = time.monotonic() - t0
        for i, (when, text) in enumerate(press_schedule):
            if not sent[i] and elapsed >= when:
                tmp = inj_path.with_suffix(".tmp")
                tmp.write_text(text, encoding="utf-8")
                os.replace(tmp, inj_path)
                sent[i] = True
        if not shot_requested and elapsed >= 15.5 + settle_sec:
            Path(f"{prefix}.shot").write_text("", encoding="utf-8")
            shot_requested = True
        if shot_ppm.exists() and shot_ppm.stat().st_size > 10000:
            time.sleep(0.3)
            break
        if proc.poll() is not None:
            exited_early = True
            break
        time.sleep(0.2)

    t_close = time.monotonic()
    if not exited_early:
        for _ in range(10):
            close_process_windows(proc.pid)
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
    native_enabled = bool(re.search(r"Registered native guest renderer .*enabled=true", log_text))
    passed = rc == 0 and not exited_early and not native_enabled and shot_ppm.exists()
    return {
        "case": name,
        "passed": passed,
        "exit_code": rc,
        "shutdown_ms": shutdown_ms,
        "ppm_path": str(shot_ppm),
        "log_path": str(log_path),
    }


def run_live_3d_case(
    exe: Path,
    game_data_root: Path,
    backend: str,
    level: str,
    render_scale: float,
    out_bmp: Path,
    log_dir: Path,
    frame_delay: int = 70,
    timeout_sec: float = 45.0,
) -> dict:
    name = f"{backend}_live3d_{level.lower()}"
    log_path = log_dir / f"{name}.log"
    inj_path = log_dir / f"{name}_inject.txt"
    cmd = [
        str(exe),
        f"--log_file={log_path}",
        f"--game_data_root={game_data_root}",
        f"--gpu={backend}",
        "--resolution_scale=1",
        "--mnk_mode=false",
        "--native_guest_renderer=true",
        "--native_render_msaa=4",
        f"--native_render_scale={render_scale}",
        "--native_render_shadows=true",
        "--native_render_overlay_2d=true",
        f"--native_capture_frame_delay={frame_delay}",
        f"--native_capture_frame_path={out_bmp}",
        f"--quick_launch_level={level}",
        f"--input_inject_file={inj_path}",
    ]
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd, cwd=str(game_data_root.parent))
    press_schedule = [(7.0, "START 0.25\n"), (10.5, "A 0.25\n"), (13.0, "A 0.25\n"), (15.5, "A 0.25\n")]
    sent = [False] * len(press_schedule)
    exited_early = False
    captured = False
    while time.monotonic() - t0 < timeout_sec:
        elapsed = time.monotonic() - t0
        for i, (when, text) in enumerate(press_schedule):
            if not sent[i] and elapsed >= when:
                tmp = inj_path.with_suffix(".tmp")
                tmp.write_text(text, encoding="utf-8")
                os.replace(tmp, inj_path)
                sent[i] = True
        if out_bmp.exists() and out_bmp.stat().st_size > 10000:
            captured = True
            time.sleep(0.3)
            break
        if proc.poll() is not None:
            exited_early = True
            break
        time.sleep(0.2)

    t_close = time.monotonic()
    if not exited_early:
        for _ in range(10):
            close_process_windows(proc.pid)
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
    fatal_hits = [m.group(0) for pat in FATAL_PATTERNS if (m := pat.search(log_text))]
    summary_m = re.search(r"SimpsonsNativeRenderer live 3D summary.*", log_text)
    bmp_info = analyze_bmp(out_bmp) if captured else None
    passed = (
        rc == 0
        and not exited_early
        and not fatal_hits
        and captured
        and bmp_info is not None
        and bmp_info["non_black_ratio"] >= 0.85
    )
    return {
        "case": name,
        "passed": passed,
        "exit_code": rc,
        "shutdown_ms": shutdown_ms,
        "fatal_hits": fatal_hits,
        "summary": summary_m.group(0) if summary_m else "",
        "capture": bmp_info,
        "bmp_path": str(out_bmp),
        "log_path": str(log_path),
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True, help="Path to simpsons.exe")
    ap.add_argument("--game-data", default="", help="Path to extracted game data root")
    ap.add_argument("--dwell", type=float, default=4.5, help="Dwell time per mode (seconds)")
    ap.add_argument("--live-3d", action="store_true", help="Also run live 3D gameplay parity on D3D12 & Vulkan")
    ap.add_argument("--xenos-parity", action="store_true", help="Also compare Native vs Emulated Xenos SSIM on settled gameplay")
    ap.add_argument("--level", default="LAND_OF_CHOCOLATE", help="Episode for --live-3d mode")
    ap.add_argument("--render-scale", type=float, default=1.25, help="Native 3D render scale for --live-3d")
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

    live3d_results = []
    xenos_parity = None
    if args.live_3d or args.xenos_parity:
        frame_delay = 520 if args.xenos_parity else 70
        for backend in ("d3d12", "vulkan"):
            bmp_out = log_dir / f"live3d_{backend}.bmp"
            lres = run_live_3d_case(
                exe,
                game_data_root,
                backend,
                args.level,
                args.render_scale,
                bmp_out,
                log_dir,
                frame_delay=frame_delay,
            )
            live3d_results.append(lres)
            if not lres["passed"]:
                all_ok = False
        if len(live3d_results) == 2 and live3d_results[0]["capture"] and live3d_results[1]["capture"]:
            rgb0 = live3d_results[0]["capture"]["mean_rgb"]
            rgb1 = live3d_results[1]["capture"]["mean_rgb"]
            max_rgb_diff = max(abs(a - b) for a, b in zip(rgb0, rgb1))
            if max_rgb_diff > 12.0:
                all_ok = False
            native_cross = compute_image_parity(
                Path(live3d_results[0]["bmp_path"]), Path(live3d_results[1]["bmp_path"])
            )
        else:
            native_cross = None

        if args.xenos_parity:
            emu_res = run_emulated_xenos_3d_case(exe, game_data_root, args.level, log_dir)
            d3d_vs_emu = (
                compute_image_parity(Path(emu_res["ppm_path"]), Path(live3d_results[0]["bmp_path"]))
                if emu_res["passed"] and live3d_results[0]["passed"]
                else None
            )
            vk_vs_emu = (
                compute_image_parity(Path(emu_res["ppm_path"]), Path(live3d_results[1]["bmp_path"]))
                if emu_res["passed"] and live3d_results[1]["passed"]
                else None
            )
            xenos_ok = (
                emu_res["passed"]
                and d3d_vs_emu is not None
                and vk_vs_emu is not None
                and d3d_vs_emu["ssim"] >= 0.62
                and vk_vs_emu["ssim"] >= 0.62
                and (native_cross is None or native_cross["ssim"] >= 0.96)
            )
            if not xenos_ok:
                all_ok = False
            xenos_parity = {
                "passed": xenos_ok,
                "emulated_xenos": emu_res,
                "d3d12_vs_xenos": d3d_vs_emu,
                "vulkan_vs_xenos": vk_vs_emu,
                "d3d12_vs_vulkan": native_cross,
            }

    print(
        json.dumps(
            {
                "passed": all_ok,
                "captures": captures,
                "results": results,
                "live_3d": live3d_results,
                "xenos_parity": xenos_parity,
            },
            indent=2,
        )
    )
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
