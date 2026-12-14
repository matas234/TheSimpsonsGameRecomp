#!/usr/bin/env python3
"""SSIM tests at fixed locations: native against emulated, and against a baseline.

A location is an exact save of the game (snapshot) plus a camera pose, recorded
in the game with F11 (see docs/ssim-testing.md). Each location runs in its own
launch: the level quick-loads, the world is frozen, the location's snapshot goes
under the frozen game and both renderers capture the same frame.

  ssim_suite.py record LEVEL              play the level and record locations
  ssim_suite.py run [--level L] [--location NAME] [--update-baseline]
  ssim_suite.py script LEVEL FILE         run a raw command file (debugging)
"""

from __future__ import annotations

import argparse
import ctypes
import json
import subprocess
import sys
import time
import tomllib
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from native_parity_bench import close_process_windows, compute_image_parity

REPO = Path(__file__).resolve().parents[2]
DEFAULT_EXE = REPO / "simpsons/out/build/win-amd64-relwithdebinfo/simpsons.exe"
DEFAULT_DATA = REPO / "extracted"
DEFAULT_LOCATIONS = REPO / "tests/ssim"
DEFAULT_OUT = REPO / "tests/ssim/out"
SETTLE_FRAMES = 20
# Seconds without a file read before a shot: the scenery streams in after a load.
LOAD_QUIET_SEC = 3
# A command that reports nothing for this long has hung (a snapshot load can).
STALL_SEC = 120.0
# Below this against emulated a shot is broken (a snapshot load sometimes drops
# the level's scenery), so it never becomes a baseline.
BASELINE_MIN_SSIM = 0.8


@dataclass
class Location:
    name: str
    level: str
    snapshot: Path
    camera: list[float]


@dataclass
class GameRun:
    exe: Path
    game_data: Path
    level: str
    log_dir: Path
    extra_args: list[str]
    timeout_sec: float = 600.0


def load_locations(folder: Path) -> list[Location]:
    with open(folder / "locations.toml", "rb") as file:
        entries = tomllib.load(file).get("location", [])
    return [
        Location(e["name"], e["level"], folder / e["snapshot"], e["camera"])
        for e in entries
    ]


def game_command(run: GameRun, extra: list[str], automated: bool = True) -> list[str]:
    """automated: the script drives the game, so the player's input is off."""
    inputs = ["--mnk_mode=false"]
    return [
        str(run.exe),
        f"--log_file={run.log_dir / (run.level.lower() + '.log')}",
        f"--game_data_root={run.game_data}",
        "--gpu=d3d12",
        "--resolution_scale=1",
        "--native_guest_renderer=true",
        "--native_render_msaa=4",
        f"--quick_launch_level={run.level}",
        "--quick_launch_fast_title=true",
        *(inputs if automated else []),
        *run.extra_args,
        *extra,
    ]


_JOB_HANDLES: list[int] = []


def kill_with_harness(process: subprocess.Popen) -> None:
    """Puts the game in a job that Windows kills when this script exits."""
    if sys.platform != "win32":
        return
    kernel32 = ctypes.windll.kernel32
    kernel32.CreateJobObjectW.restype = ctypes.c_void_p
    job = kernel32.CreateJobObjectW(None, None)
    # JOBOBJECT_EXTENDED_LIMIT_INFORMATION, LimitFlags at offset 16.
    info = (ctypes.c_byte * 144)()
    ctypes.c_uint32.from_buffer(info, 16).value = 0x2000  # KILL_ON_JOB_CLOSE
    kernel32.SetInformationJobObject(ctypes.c_void_p(job), 9, info, len(info))
    kernel32.AssignProcessToJobObject(
        ctypes.c_void_p(job), ctypes.c_void_p(int(process._handle))
    )
    _JOB_HANDLES.append(job)


def close_game(process: subprocess.Popen) -> None:
    for _ in range(15):
        close_process_windows(process.pid)
        if process.poll() is not None:
            return
        time.sleep(0.2)
    process.kill()
    process.wait(timeout=10.0)


def read_status(status: Path) -> list[str]:
    if not status.exists():
        return []
    return status.read_text(encoding="utf-8").splitlines()


def run_script(run: GameRun, script: Path) -> list[str]:
    """Launches the level, runs the script and returns its status lines."""
    run.log_dir.mkdir(parents=True, exist_ok=True)
    status = Path(str(script) + ".status")
    status.unlink(missing_ok=True)
    command = game_command(run, [f"--test_script_file={script}"])
    process = subprocess.Popen(command, cwd=str(run.game_data.parent))
    kill_with_harness(process)
    try:
        wait_for_script(process, status, run.timeout_sec)
    finally:
        close_game(process)
    return read_status(status)


def wait_for_script(process: subprocess.Popen, status: Path, timeout: float) -> None:
    started = progressed = time.monotonic()
    lines = 0
    while time.monotonic() - started < timeout:
        current = read_status(status)
        if "done" in current or process.poll() is not None:
            return
        if len(current) != lines:
            lines, progressed = len(current), time.monotonic()
        if time.monotonic() - progressed > STALL_SEC:
            print(f"stalled after: {current[-1] if current else 'start'}")
            return
        time.sleep(0.2)


def shot_paths(out: Path, location: Location) -> tuple[Path, Path]:
    return out / f"{location.name}_native.ppm", out / f"{location.name}_emulated.ppm"


def location_script(location: Location, out: Path) -> str:
    native, emulated = shot_paths(out, location)
    lines = [
        "level",
        f"settle {LOAD_QUIET_SEC}",
        "freeze on",
        f"snapload {location.snapshot}",
        "camera " + " ".join(f"{value:.4f}" for value in location.camera),
        f"settle {LOAD_QUIET_SEC}",
        "renderer native",
        f"wait {SETTLE_FRAMES}",
        f"shot {native}",
        "renderer emulated",
        f"wait {SETTLE_FRAMES}",
        f"shot {emulated}",
    ]
    return "\n".join(lines) + "\n"


def score_location(location: Location, out: Path, baseline: Path) -> dict:
    native, emulated = shot_paths(out, location)
    result = {"name": location.name, "level": location.level}
    parity = compute_image_parity(native, emulated)
    result["ssim_emulated"] = parity["ssim"] if parity else None
    reference = baseline / native.name
    if reference.exists():
        regression = compute_image_parity(native, reference)
        result["ssim_baseline"] = regression["ssim"] if regression else None
    return result


def update_baseline(locations: list[Location], out: Path, baseline: Path) -> None:
    baseline.mkdir(parents=True, exist_ok=True)
    for location in locations:
        native, _ = shot_paths(out.resolve(), location)
        if native.exists():
            (baseline / native.name).write_bytes(native.read_bytes())


def print_table(results: list[dict]) -> None:
    print(f"{'location':32} {'vs emulated':>12} {'vs baseline':>12}")
    for result in results:
        emulated = result.get("ssim_emulated")
        baseline = result.get("ssim_baseline")
        print(
            f"{result['name']:32} {format_score(emulated):>12} "
            f"{format_score(baseline):>12}"
        )


def format_score(value: float | None) -> str:
    return "-" if value is None else f"{value:.4f}"


def run_location(args: argparse.Namespace, location: Location) -> bool:
    """One launch per location: a second snapshot load in one launch hangs."""
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    for path in shot_paths(out, location):
        path.unlink(missing_ok=True)
    script = out / f"{location.name}_script.txt"
    script.write_text(location_script(location, out), encoding="utf-8")
    run = GameRun(args.exe, args.game_data, location.level, out / "logs", args.game_arg)
    errors = [line for line in run_script(run, script) if not line.startswith("ok")]
    errors = [line for line in errors if line != "done"]
    for line in errors:
        print(f"{location.name}: {line}")
    return not errors


def selected_locations(args: argparse.Namespace) -> list[Location]:
    locations = load_locations(args.locations)
    if args.level:
        locations = [loc for loc in locations if loc.level == args.level]
    if args.location:
        locations = [loc for loc in locations if loc.name in args.location]
    return locations


def command_run(args: argparse.Namespace) -> int:
    locations = selected_locations(args)
    exact = {loc.name: run_location(args, loc) for loc in locations}
    baseline = args.locations / "baseline"
    results = [score_location(loc, args.out.resolve(), baseline) for loc in locations]
    for result in results:
        result["exact"] = exact[result["name"]]
    print_table(results)
    (args.out / "results.json").write_text(
        json.dumps(results, indent=2), encoding="utf-8"
    )
    if args.update_baseline:
        update_baseline(baseline_candidates(locations, results), args.out, baseline)
    return 0 if all(exact.values()) else 1


def baseline_candidates(
    locations: list[Location], results: list[dict]
) -> list[Location]:
    good = set()
    for result in results:
        score = result.get("ssim_emulated")
        if result["exact"] and score is not None and score >= BASELINE_MIN_SSIM:
            good.add(result["name"])
        else:
            print(f"{result['name']}: not saved as baseline (vs emulated {score})")
    return [loc for loc in locations if loc.name in good]


def command_record(args: argparse.Namespace) -> int:
    run = GameRun(
        args.exe, args.game_data, args.level, args.out.resolve() / "logs", args.game_arg
    )
    run.log_dir.mkdir(parents=True, exist_ok=True)
    folder = args.locations.resolve()
    command = game_command(run, [f"--test_location_dir={folder}"], automated=False)
    print(f"Recording into {folder}: fly with F6, place the family, press F11.")
    return subprocess.call(command, cwd=str(run.game_data.parent))


def command_script(args: argparse.Namespace) -> int:
    run = GameRun(
        args.exe, args.game_data, args.level, args.out.resolve() / "logs", args.game_arg
    )
    for line in run_script(run, args.file.resolve()):
        print(line)
    return 0


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE)
    parser.add_argument("--game-data", type=Path, default=DEFAULT_DATA)
    parser.add_argument("--locations", type=Path, default=DEFAULT_LOCATIONS)
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument(
        "--game-arg",
        action="append",
        default=[],
        help="extra game flag, e.g. --game-arg=--gpu=vulkan",
    )
    commands = parser.add_subparsers(dest="command", required=True)
    record = commands.add_parser("record")
    record.add_argument("level")
    run = commands.add_parser("run")
    run.add_argument("--level")
    run.add_argument("--location", action="append", help="location name, repeatable")
    run.add_argument("--update-baseline", action="store_true")
    script = commands.add_parser("script")
    script.add_argument("level")
    script.add_argument("file", type=Path)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    handlers = {"record": command_record, "run": command_run, "script": command_script}
    return handlers[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
