# Oracle Disputes Log

When two reference oracles (§7.2 of `RECOMP_ACCURACY_AUDIT.md`) disagree on expected instruction semantics, record the dispute here with the PowerISA / AltiVec manual verdict before updating any test expectations.

---

## Dispute 1 — `vmaddfp` / `vnmsubfp` Fused vs. Double-Rounded Arithmetic

- **Instructions:** `vmaddfp` (`vmaddfp128`, `vmaddcfp128`), `vnmsubfp` (`vnmsubfp128`)
- **Triggering Case:** `tools/rexglue-sdk/tests/ppc/asm/instr_vmaddfp.s` (`test_vmaddfp_1`, lane 2: `vA = vC = vB = 0x3f8ccccd` (`1.1f`))
  - Exact single-precision fused multiply-add `fmaf(1.1f, 1.1f, 1.1f)` = **`0x4013d70b`**
  - Double-rounded `(float(1.1f * 1.1f)) + 1.1f` = **`0x4013d70a`**
- **Oracles:**
  - **Existing `instr_vmaddfp.s` (inherited from Xenia cpu-tests):** expected `0x4013d70a` (double-rounded / unfused).
  - **AltiVec Technology Programming Environments Manual (Motorola/Freescale) & Power ISA v2.03+ (Book I, Vector Facility):** specifies that `vmaddfp` and `vnmsubfp` compute the intermediate product without rounding, add/subtract the third operand, and perform a **single** rounding to IEEE single precision (fused multiply-add).
- **Verdict:** Follow Rank 1 oracle (PowerISA / AltiVec PEM): **`vmaddfp` and `vnmsubfp` are fused (single-rounding)**. Updated `instr_vmaddfp.s` (`test_vmaddfp_1` lane 2 -> `0x4013d70b`) and added explicit fused-vs-unfused cancellation tests in `instr_vmaddfp.s` and `instr_vnmsubfp.s`.

---

## Dispute 2 — Record-Form (`Rc=1`) `CR0` Width (`MSR[SF]=0` vs `MSR[SF]=1`)

- **Instructions:** All fixed-point record-form instructions (`add.`, `and.`, `nor.`, `addc.`, `adde.`, `divdu.`, `divwu.`, `rldicl.`, `mulld.`, `clrldi.`, etc.)
- **Triggering Cases:** Existing hardware-recorded suite cases:
  - `instr_nor.s` (`test_nor_cr_1`): `nor. r3, r3, r3` on `0x00000000FFFFFFFF` produces `0xFFFFFFFF00000000` -> expects `CR0 = EQ` (`0x20000000`), not `LT`.
  - `instr_divdu.s` (`test_divdu_10`): `divdu. r0, r3, r0` (`0xFFFFFFFF / 1 = 0x00000000FFFFFFFF`) -> expects `CR0 = LT` (`0x80000000`), not `GT`.
  - `instr_addc.s` (`test_addc_cr_5`, `test_addc_cr_6`), `instr_adde.s` (`test_adde_cr_9`, `test_adde_cr_10`), `instr_divwu.s` (`test_divwu_13`).
- **Oracles:**
  - **Audit doc §2.3:** Claimed Xenon executes in 64-bit mode (`MSR[SF]=1`) so `emitRecordFormCompare` should compare `int64_t`.
  - **PowerISA 2.02 (Book I, §3.3.1) + Xbox 360 runtime state (`MSR[SF]=0`, 32-bit mode) + 12 existing tests:** PowerISA specifies that in 32-bit mode (`MSR[SF]=0`), 64-bit instructions still operate on 64-bit GPRs, while effective addresses are masked to 32 bits and **all record-form (`Rc=1`) instructions set `CR0` by comparing the low 32 bits (`bits 32:63`, signed `int32_t`) against zero**. Xbox 360 executes all game code with `MSR[SF]=0`.
- **Verdict:** Audit claim disproved per §7.1 Ground Rule 1. Keep `emitRecordFormCompare` comparing `int32_t` (`rD.s32`) to match Xbox 360 `MSR[SF]=0` hardware semantics, and lock in explicit `MSR[SF]=0` tests in `instr_record_form_64.s`.
