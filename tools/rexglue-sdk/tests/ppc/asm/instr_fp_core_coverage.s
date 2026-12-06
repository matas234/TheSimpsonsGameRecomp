# High-frequency PowerPC FP & VMX128 instruction coverage tests (T1).
# Covers game-hot opcodes flagged by tools/bench/ppc_opcode_coverage.py:
#   fadds, fsubs, fmuls, fdivs, fmsubs, fmr, fneg, frsp, fcfid, fcmpu, vmulfp128

test_fadds_basic:
  #_ REGISTER_IN f2 1.5
  #_ REGISTER_IN f3 -0.25
  fadds f1, f2, f3
  blr
  #_ REGISTER_OUT f1 1.25

test_fsubs_basic:
  #_ REGISTER_IN f2 10.5
  #_ REGISTER_IN f3 2.25
  fsubs f1, f2, f3
  blr
  #_ REGISTER_OUT f1 8.25

test_fmuls_basic:
  #_ REGISTER_IN f2 -3.5
  #_ REGISTER_IN f3 4.0
  fmuls f1, f2, f3
  blr
  #_ REGISTER_OUT f1 -14.0

test_fdivs_basic:
  #_ REGISTER_IN f2 9.0
  #_ REGISTER_IN f3 4.0
  fdivs f1, f2, f3
  blr
  #_ REGISTER_OUT f1 2.25

test_fmsubs_no_double_rounding:
  # Single-precision inputs matching PowerISA single-rounding fmsubs(a, c, b):
  # a = 1 + 2^-23, c = 1 - 2^-23, b = -(2^24 + 2.0) -> same exact result 2^24 + 2.0.
  #_ REGISTER_IN f2 0x3FF0000020000000
  #_ REGISTER_IN f3 0x3FEFFFFFC0000000
  #_ REGISTER_IN f4 0xC170000020000000
  fmsubs f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0x4170000020000000

test_fmr_preserves_nan_bits:
  #_ REGISTER_IN f2 0xFFF8000012345678
  fmr f1, f2
  blr
  #_ REGISTER_OUT f1 0xFFF8000012345678

test_fneg_flips_sign_bit_only:
  #_ REGISTER_IN f2 0x3FF8000000000000
  fneg f1, f2
  blr
  #_ REGISTER_OUT f1 0xBFF8000000000000

test_fneg_negative_zero:
  #_ REGISTER_IN f2 0x8000000000000000
  fneg f1, f2
  blr
  #_ REGISTER_OUT f1 0x0000000000000000

test_frsp_round_to_single:
  # 1.0 + 2^-24 + 2^-50 rounds UP to 1.0 + 2^-23 (0x3FF0000020000000) in f32.
  #_ REGISTER_IN f2 0x3FF0000010000004
  frsp f1, f2
  blr
  #_ REGISTER_OUT f1 0x3FF0000020000000

test_fcfid_negative_int64:
  # f2 holds signed int64 -42 (0xFFFFFFFFFFFFFFD6) -> -42.0
  #_ REGISTER_IN f2 0xFFFFFFFFFFFFFFD6
  fcfid f1, f2
  blr
  #_ REGISTER_OUT f1 -42.0

test_fcfid_large_positive:
  # 0x0000000100000000 = 2^32 = 4294967296.0 (0x41F0000000000000)
  #_ REGISTER_IN f2 0x0000000100000000
  fcfid f1, f2
  blr
  #_ REGISTER_OUT f1 0x41F0000000000000

test_fcmpu_lt:
  #_ REGISTER_IN f2 -2.0
  #_ REGISTER_IN f3 3.0
  fcmpu cr0, f2, f3
  blr
  #_ REGISTER_OUT cr0 0x8

test_fcmpu_gt:
  #_ REGISTER_IN f2 5.0
  #_ REGISTER_IN f3 3.0
  fcmpu cr0, f2, f3
  blr
  #_ REGISTER_OUT cr0 0x4

test_fcmpu_eq_signed_zeros:
  #_ REGISTER_IN f2 0x8000000000000000
  #_ REGISTER_IN f3 0x0000000000000000
  fcmpu cr0, f2, f3
  blr
  #_ REGISTER_OUT cr0 0x2

test_fcmpu_unordered_nan:
  #_ REGISTER_IN f2 0x7FF8000000000000
  #_ REGISTER_IN f3 1.0
  fcmpu cr0, f2, f3
  blr
  #_ REGISTER_OUT cr0 0x1

test_vmulfp128_basic:
  # v3 = [2.0, -3.0, 0.5, -4.0]
  # v4 = [4.0, 5.0, -8.0, -2.5]
  # v5 = [8.0, -15.0, -4.0, 10.0]
  #_ REGISTER_IN v3 [40000000, C0400000, 3F000000, C0800000]
  #_ REGISTER_IN v4 [40800000, 40A00000, C1000000, C0200000]
  vmulfp128 v5, v3, v4
  blr
  #_ REGISTER_OUT v5 [41000000, C1700000, C0800000, 41200000]
