#!/usr/bin/env python3
"""T7 crash-safety fault-injection test for atomic save-slot overwrites.

Spawns a child writer process that continuously overwrites a 64 KiB checksummed
save file using the exact atomic temp-file + flush + replace protocol used by
rex::filesystem::WriteFileAtomic / HostPathEntry::OpenAtomicOverwrite, and kills
the child mid-write via TerminateProcess (Windows) / SIGKILL (POSIX) across N
randomized iterations.

Invariant checked after EVERY kill:
  1. The target save file exists and has the exact expected 64 KiB size (never
     0 bytes and never partially truncated).
  2. Its magic header and SHA-256 payload digest are intact.
  3. Its monotonic save generation never decreases.
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import os
import pathlib
import random
import struct
import subprocess
import sys
import tempfile
import time


MAGIC = b"TSGRSAVE"
PAYLOAD_SIZE = 65536
HEADER_SIZE = 8 + 8 + 32  # magic(8) + generation(u64) + sha256(32)
BODY_SIZE = PAYLOAD_SIZE - HEADER_SIZE

MOVEFILE_REPLACE_EXISTING = 0x1
MOVEFILE_WRITE_THROUGH = 0x8


def make_save_payload(generation: int) -> bytes:
    pattern = bytes([(generation + i * 31) & 0xFF for i in range(256)])
    body = (pattern * ((BODY_SIZE // len(pattern)) + 1))[:BODY_SIZE]
    digest = hashlib.sha256(struct.pack("<Q", generation) + body).digest()
    return MAGIC + struct.pack("<Q", generation) + digest + body


def verify_save_file(path: pathlib.Path) -> int:
    data = path.read_bytes()
    if len(data) != PAYLOAD_SIZE:
        raise AssertionError(f"truncated/wrong save size: got {len(data)}, expected {PAYLOAD_SIZE}")
    if data[:8] != MAGIC:
        raise AssertionError(f"corrupt save magic: {data[:8]!r}")
    (generation,) = struct.unpack("<Q", data[8:16])
    expected_digest = data[16:48]
    body = data[48:]
    actual_digest = hashlib.sha256(struct.pack("<Q", generation) + body).digest()
    if actual_digest != expected_digest:
        raise AssertionError(f"checksum mismatch at generation {generation}")
    return generation


def atomic_write_file(target: pathlib.Path, data: bytes, seq: int) -> None:
    tmp = target.parent / f"{target.name}.rextmp.{os.getpid()}.{seq}"
    flags = os.O_WRONLY | os.O_CREAT | os.O_TRUNC | getattr(os, "O_BINARY", 0)
    fd = os.open(str(tmp), flags, 0o600)
    try:
        # Write in multiple chunks so kills can land mid-write as well as mid-flush/rename.
        mv = memoryview(data)
        offset = 0
        chunk = 8192
        while offset < len(mv):
            written = os.write(fd, mv[offset : offset + chunk])
            offset += written
        os.fsync(fd)
    finally:
        os.close(fd)

    if sys.platform == "win32":
        kernel32 = ctypes.windll.kernel32
        kernel32.MoveFileExW.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32]
        kernel32.MoveFileExW.restype = ctypes.c_int
        ok = kernel32.MoveFileExW(
            str(tmp), str(target), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH
        )
        if not ok:
            err = ctypes.get_last_error()
            try:
                tmp.unlink(missing_ok=True)
            except OSError:
                pass
            raise OSError(f"MoveFileExW failed with error {err}")
    else:
        os.replace(tmp, target)


def run_worker(target: pathlib.Path, start_gen: int) -> int:
    # Signal parent that Python startup is finished and writes are starting.
    os.write(1, b"R")
    gen = start_gen
    seq = 0
    while True:
        gen += 1
        seq += 1
        payload = make_save_payload(gen)
        atomic_write_file(target, payload, seq)


def main() -> int:
    parser = argparse.ArgumentParser(description="T7 atomic save crash fault-injection test")
    parser.add_argument("--iterations", type=int, default=100)
    parser.add_argument("--seed", type=int, default=20261206)
    parser.add_argument("--worker-target", type=pathlib.Path, default=None)
    parser.add_argument("--worker-start-gen", type=int, default=0)
    args = parser.parse_args()

    if args.worker_target is not None:
        return run_worker(args.worker_target, args.worker_start_gen)

    rng = random.Random(args.seed)
    with tempfile.TemporaryDirectory(prefix="simpsons_save_fault_") as tmpdir:
        tmp_path = pathlib.Path(tmpdir)
        save_path = tmp_path / "save0.bin"

        # Seed initial generation 1 save.
        atomic_write_file(save_path, make_save_payload(1), 0)
        last_gen = verify_save_file(save_path)
        assert last_gen == 1

        commits_observed = 0
        orphans_observed = 0
        for i in range(args.iterations):
            proc = subprocess.Popen(
                [
                    sys.executable,
                    str(pathlib.Path(__file__).resolve()),
                    "--worker-target",
                    str(save_path),
                    "--worker-start-gen",
                    str(last_gen),
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
            )
            # Wait until worker enters its write loop, then kill at randomized
            # 0..12 ms offsets so kills land mid-write, mid-fsync, and mid-replace.
            assert proc.stdout is not None
            proc.stdout.read(1)
            delay_s = rng.uniform(0.0, 0.012)
            if delay_s > 0.0:
                time.sleep(delay_s)
            proc.kill()
            proc.stdout.close()
            proc.wait(timeout=5)

            gen = verify_save_file(save_path)
            if gen < last_gen:
                raise AssertionError(
                    f"generation regressed on iteration {i}: {gen} < {last_gen}"
                )
            if gen > last_gen:
                commits_observed += 1
                last_gen = gen

            # Clean up orphaned staging temp files after counting them (matches
            # HostPathDevice ignoring .rextmp.* files left by hard crashes).
            for entry in tmp_path.iterdir():
                if ".rextmp." in entry.name:
                    orphans_observed += 1
                    try:
                        entry.unlink()
                    except OSError:
                        pass

        if args.iterations >= 10 and commits_observed == 0 and orphans_observed == 0:
            raise AssertionError("fault-injection worker never reached active writes")

        print(
            json.dumps(
                {
                    "passed": True,
                    "iterations": args.iterations,
                    "final_generation": last_gen,
                    "commits_observed": commits_observed,
                    "orphaned_staging_files_recovered": orphans_observed,
                },
                indent=2,
            )
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
