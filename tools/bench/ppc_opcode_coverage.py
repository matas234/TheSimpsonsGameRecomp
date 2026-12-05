#!/usr/bin/env python3
"""T1 PPC opcode coverage analyzer for TheSimpsonsGameRecomp.

Scans all recompiled PowerPC functions in simpsons/generated/default/simpsons_recomp.*.cpp
(reading the disassembled instruction comments emitted by rexglue codegen), builds a
frequency histogram of every PPC mnemonic actually used by default.xex, and diffs it
against the mnemonics covered by tools/rexglue-sdk/tests/ppc/asm/*.s.
"""

from __future__ import annotations

import argparse
from collections import Counter
import json
import pathlib
import re
import sys

# Matches codegen disassembly comments like: "\t// fmadds f0,f1,f2,f3"
RECOMP_ASM_RE = re.compile(r"^\t// ([a-z][a-z0-9_.+-]*)(?:\s|$)")

# Matches instructions in PPC test .s files (skipping labels, directives, comments).
TEST_ASM_RE = re.compile(r"^\s+([a-z][a-z0-9_.+-]*)(?:\s|$)")

# Branch/control-flow/pseudo mnemonics lowered by CFG analysis rather than per-op tests.
CONTROL_FLOW_MNEMONICS = {
    "b", "ba", "bl", "bla", "blr", "blrl", "bctr", "bctrl",
    "bc", "bca", "bcl", "bcla", "bclr", "bclrl", "bcctr", "bcctrl",
    "beq", "bne", "blt", "ble", "bgt", "bge", "bdnz", "bdz", "bdnzf", "bdnzt",
    "beqlr", "bnelr", "bltlr", "blelr", "bgtlr", "bgelr", "bdnzlr", "bdzlr",
    "beqctr", "bnectr", "bltctr", "blectr", "bgtctr", "bgectr",
    "bso", "bns", "bun", "bnu", "bsolr", "bnslr", "bunlr", "bnulr",
    "nop", "trap", "tw", "twi", "td", "tdi", "sc",
    "mflr", "mtlr", "mfctr", "mtctr", "mfcr", "mtcrf", "mtocrf", "mfocrf",
    "mfxer", "mtxer", "mcrf", "cror", "crxor", "crand", "crandc", "crnor",
    "creqv", "crnand", "crorc", "crset", "crclr", "crmove", "crnot",
    "li", "lis", "mr", "not", "sub", "subi", "subis", "la",
    "clrlwi", "clrrwi", "clrlslwi", "clrldi", "extlwi", "extrwi", "inslwi", "insrwi",
    "rotlwi", "rotrwi", "rotlw", "slwi", "srwi", "sldi", "srdi", "rotldi", "rotrdi",
    "cmplwi", "cmplw", "cmpwi", "cmpw", "cmpldi", "cmpld", "cmpdi", "cmpd",
    "dcbt", "dcbtst", "dcbz", "dcbz128", "dcbf", "dcbst", "icbi", "eieio", "sync", "lwsync",
}


def canonicalize_mnemonic(mnem: str) -> str:
    # Strip branch prediction hints (+ / -) and record suffix (.) for base-op matching.
    m = mnem.rstrip("+-")
    if m.endswith("."):
        m = m[:-1]
    return m


def scan_game_opcodes(gen_dir: pathlib.Path) -> tuple[Counter[str], Counter[str]]:
    raw_counts: Counter[str] = Counter()
    base_counts: Counter[str] = Counter()
    for path in sorted(gen_dir.glob("simpsons_recomp.*.cpp")):
        with path.open("r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                if line.startswith("\t// "):
                    m = RECOMP_ASM_RE.match(line)
                    if m:
                        tok = m.group(1)
                        raw_counts[tok] += 1
                        base_counts[canonicalize_mnemonic(tok)] += 1
    return raw_counts, base_counts


def scan_test_opcodes(asm_dir: pathlib.Path) -> tuple[set[str], set[str]]:
    raw_tested: set[str] = set()
    base_tested: set[str] = set()
    for path in sorted(asm_dir.glob("*.s")):
        # Also credit the filename stem (e.g., instr_fmadds.s -> fmadds).
        stem = path.stem
        if stem.startswith("instr_"):
            op = stem[len("instr_"):]
            raw_tested.add(op)
            base_tested.add(canonicalize_mnemonic(op))
        with path.open("r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                stripped = line.strip()
                if not stripped or stripped.startswith("#") or stripped.startswith(".") or stripped.endswith(":"):
                    continue
                m = TEST_ASM_RE.match(line)
                if m:
                    tok = m.group(1)
                    raw_tested.add(tok)
                    base_tested.add(canonicalize_mnemonic(tok))
    return raw_tested, base_tested


def main() -> int:
    parser = argparse.ArgumentParser(description="T1 PPC opcode coverage report")
    repo = pathlib.Path(__file__).resolve().parents[2]
    parser.add_argument("--gen-dir", type=pathlib.Path, default=repo / "simpsons" / "generated" / "default")
    parser.add_argument("--asm-dir", type=pathlib.Path, default=repo / "tools" / "rexglue-sdk" / "tests" / "ppc" / "asm")
    parser.add_argument("--json", action="store_true", help="Emit full JSON report")
    parser.add_argument("--top", type=int, default=25, help="Show top N untested opcodes")
    args = parser.parse_args()

    raw_game, base_game = scan_game_opcodes(args.gen_dir)
    _raw_tested, base_tested = scan_test_opcodes(args.asm_dir)

    all_non_cf = {op: cnt for op, cnt in base_game.items() if op not in CONTROL_FLOW_MNEMONICS}
    covered = {op: cnt for op, cnt in all_non_cf.items() if op in base_tested}
    uncovered = sorted(
        ((op, cnt) for op, cnt in all_non_cf.items() if op not in base_tested),
        key=lambda kv: (-kv[1], kv[0]),
    )

    total_insts = sum(all_non_cf.values())
    covered_insts = sum(covered.values())
    op_pct = (100.0 * len(covered) / len(all_non_cf)) if all_non_cf else 100.0
    inst_pct = (100.0 * covered_insts / total_insts) if total_insts else 100.0

    report = {
        "total_game_instructions": sum(raw_game.values()),
        "unique_base_opcodes_non_cf": len(all_non_cf),
        "covered_base_opcodes_non_cf": len(covered),
        "opcode_coverage_pct": round(op_pct, 2),
        "weighted_instruction_coverage_pct": round(inst_pct, 2),
        "top_uncovered": [{"opcode": op, "count": cnt} for op, cnt in uncovered[: args.top]],
    }

    if args.json:
        print(json.dumps(report, indent=2))
    else:
        print(
            f"T1 PPC Opcode Coverage: {len(covered)}/{len(all_non_cf)} non-CF base opcodes "
            f"({op_pct:.1f}%), {covered_insts:,}/{total_insts:,} weighted instructions ({inst_pct:.2f}%)"
        )
        if uncovered:
            print(f"Top {min(args.top, len(uncovered))} uncovered non-CF opcodes by game frequency:")
            for op, cnt in uncovered[: args.top]:
                print(f"  {op:20s} {cnt:10,d}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
