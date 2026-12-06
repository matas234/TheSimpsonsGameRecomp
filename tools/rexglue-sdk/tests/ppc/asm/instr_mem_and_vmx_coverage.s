# High-frequency PowerPC memory, scalar, FP, and VMX128 instruction coverage (T1).
# Covers the top uncovered game opcodes from tools/bench/ppc_opcode_coverage.py:
#   lfs, stfs, stwu, std, ld, lbz, lvx128, stb, stvx128, lfd, stwx, stfd, lbzx,
#   lfsx, xori, stfiwx, stbx, stfsx, lhzx, fsqrts, vspltw128, sthx, stvlx128,
#   vcfux, vsraw, vmaddfp128, lfdx, vrefp, vcmpgtfp, lwa, vadduwm, vaddsws,
#   vmaddcfp128, lvx, stvx, vaddubm, vsubsws, vsel128, vperm128, lhax, fdiv,
#   fsub, stfdx, vmrghw128, vsrw, vrsqrtefp, rldimi, vcmpgtfp128, lwbrx

test_cov_lfs_stfs:
  # Load single-precision float 1.5 (0x3FC00000) -> double 1.5, store back to +4
  #_ MEMORY_IN 10001400 3FC00000 00000000
  #_ REGISTER_IN r4 0x10001400
  lfs f1, 0(r4)
  stfs f1, 4(r4)
  blr
  #_ REGISTER_OUT f1 1.5
  #_ MEMORY_OUT 10001400 3FC00000 3FC00000

test_cov_lfsx_stfsx:
  # Indexed single-precision load/store of -3.25 (0xC0500000)
  #_ MEMORY_IN 10001410 00000000 C0500000 00000000
  #_ REGISTER_IN r4 0x10001410
  #_ REGISTER_IN r5 0x4
  #_ REGISTER_IN r6 0x8
  lfsx f1, r4, r5
  stfsx f1, r4, r6
  blr
  #_ REGISTER_OUT f1 -3.25
  #_ MEMORY_OUT 10001410 00000000 C0500000 C0500000

test_cov_lfd_stfd:
  # Load/store 64-bit double -12.75 (0xC029800000000000)
  #_ MEMORY_IN 10001420 C0298000 00000000 00000000 00000000
  #_ REGISTER_IN r4 0x10001420
  lfd f1, 0(r4)
  stfd f1, 8(r4)
  blr
  #_ REGISTER_OUT f1 -12.75
  #_ MEMORY_OUT 10001420 C0298000 00000000 C0298000 00000000

test_cov_lfdx_stfdx:
  # Indexed double load/store of 6.5 (0x401A000000000000)
  #_ MEMORY_IN 10001430 401A0000 00000000 00000000 00000000
  #_ REGISTER_IN r4 0x10001430
  #_ REGISTER_IN r5 0x0
  #_ REGISTER_IN r6 0x8
  lfdx f1, r4, r5
  stfdx f1, r4, r6
  blr
  #_ REGISTER_OUT f1 6.5
  #_ MEMORY_OUT 10001430 401A0000 00000000 401A0000 00000000

test_cov_stfiwx:
  # Store low 32 bits of f1 raw representation to indexed address
  #_ MEMORY_IN 10001440 00000000
  #_ REGISTER_IN r4 0x10001440
  #_ REGISTER_IN f1 0x00000000DEADBEEF
  stfiwx f1, r0, r4
  blr
  #_ MEMORY_OUT 10001440 DEADBEEF

test_cov_stwu:
  # Store word with update: writes r5 to r4-4 and updates r4 = r4-4
  #_ MEMORY_IN 10001450 00000000 00000000
  #_ REGISTER_IN r4 0x10001454
  #_ REGISTER_IN r5 0x12345678
  stwu r5, -4(r4)
  blr
  #_ REGISTER_OUT r4 0x10001450
  #_ MEMORY_OUT 10001450 12345678 00000000

test_cov_ld_std:
  # Load/store 64-bit big-endian doubleword
  #_ MEMORY_IN 10001460 01234567 89ABCDEF 00000000 00000000
  #_ REGISTER_IN r4 0x10001460
  ld r3, 0(r4)
  std r3, 8(r4)
  blr
  #_ REGISTER_OUT r3 0x0123456789ABCDEF
  #_ MEMORY_OUT 10001460 01234567 89ABCDEF 01234567 89ABCDEF

test_cov_lbz_stb_lbzx_stbx:
  # Byte loads/stores (zero-extending)
  #_ MEMORY_IN 10001470 A5000000
  #_ REGISTER_IN r4 0x10001470
  #_ REGISTER_IN r5 0x1
  #_ REGISTER_IN r6 0x2
  lbz r3, 0(r4)
  stb r3, 1(r4)
  lbzx r7, r4, r5
  stbx r7, r4, r6
  blr
  #_ REGISTER_OUT r3 0x00000000000000A5
  #_ REGISTER_OUT r7 0x00000000000000A5
  #_ MEMORY_OUT 10001470 A5A5A500

test_cov_lhzx_sthx_lhax:
  # Halfword indexed zero-extend, store, and sign-extend (0x8001 -> -32767)
  #_ MEMORY_IN 10001480 80010000
  #_ REGISTER_IN r4 0x10001480
  #_ REGISTER_IN r5 0x0
  #_ REGISTER_IN r6 0x2
  lhzx r3, r4, r5
  sthx r3, r4, r6
  lhax r7, r4, r6
  blr
  #_ REGISTER_OUT r3 0x0000000000008001
  #_ REGISTER_OUT r7 0xFFFFFFFFFFFF8001
  #_ MEMORY_OUT 10001480 80018001

test_cov_stwx_lwa_lwbrx:
  # Indexed word store, sign-extending load word algebraic, and byte-reversed word load
  #_ MEMORY_IN 10001490 00000000 00000000
  #_ REGISTER_IN r4 0x10001490
  #_ REGISTER_IN r5 0x4
  #_ REGISTER_IN r6 0x80001234
  stwx r6, r4, r5
  lwa r3, 4(r4)
  lwbrx r7, r4, r5
  blr
  #_ REGISTER_OUT r3 0xFFFFFFFF80001234
  #_ REGISTER_OUT r7 0x0000000034120080
  #_ MEMORY_OUT 10001490 00000000 80001234

test_cov_lvx_stvx_lvx128_stvx128:
  # Aligned 16-byte vector load/store (standard VMX and VMX128)
  #_ MEMORY_IN 100014A0 11223344 55667788 99AABBCC DDEEFF00 00000000 00000000 00000000 00000000 00000000 00000000 00000000 00000000
  #_ REGISTER_IN r4 0x100014A0
  #_ REGISTER_IN r5 0x10
  #_ REGISTER_IN r6 0x20
  lvx v3, r0, r4
  stvx v3, r4, r5
  lvx128 v4, r4, r5
  stvx128 v4, r4, r6
  blr
  #_ REGISTER_OUT v3 [11223344, 55667788, 99AABBCC, DDEEFF00]
  #_ REGISTER_OUT v4 [11223344, 55667788, 99AABBCC, DDEEFF00]
  #_ MEMORY_OUT 100014C0 11223344 55667788 99AABBCC DDEEFF00

test_cov_stvlx128_aligned:
  # Aligned stvlx128 writes all 16 bytes when EA & 0xF == 0
  #_ MEMORY_IN 100014E0 00000000 00000000 00000000 00000000
  #_ REGISTER_IN r4 0x100014E0
  #_ REGISTER_IN v3 [01020304, 05060708, 090A0B0C, 0D0E0F10]
  stvlx128 v3, r0, r4
  blr
  #_ MEMORY_OUT 100014E0 01020304 05060708 090A0B0C 0D0E0F10

test_cov_xori_rldimi:
  # Scalar bitwise xori and 64-bit rotate-left-doubleword-immediate-mask-insert
  #_ REGISTER_IN r4 0x0000000012345678
  #_ REGISTER_IN r5 0xFFFF000000000000
  xori r3, r4, 0xFFFF
  # Insert bits [48..63] of r4 (0x5678) shifted left by 16 into bits [32..47] of r5
  rldimi r5, r4, 16, 32
  blr
  #_ REGISTER_OUT r3 0x000000001234A987
  #_ REGISTER_OUT r5 0xFFFF000056780000

test_cov_fsub_fdiv_fsqrts:
  # Double fsub/fdiv and single fsqrts
  #_ REGISTER_IN f2 25.0
  #_ REGISTER_IN f3 9.0
  #_ REGISTER_IN f4 2.0
  fsub f1, f2, f3
  fdiv f5, f1, f4
  fsqrts f6, f3
  blr
  #_ REGISTER_OUT f1 16.0
  #_ REGISTER_OUT f5 8.0
  #_ REGISTER_OUT f6 3.0

test_cov_vmx_int_ops:
  # vadduwm, vaddubm, vaddsws (saturating), vsubsws (saturating), vsrw, vsraw
  #_ REGISTER_IN v4 [7FFFFFFF, 80000000, 00000010, FFFFFFF0]
  #_ REGISTER_IN v5 [00000002, FFFFFFFF, 00000002, 00000004]
  vadduwm v6, v4, v5
  vaddsws v7, v4, v5
  vsubsws v8, v4, v5
  vsrw v9, v4, v5
  vsraw v10, v4, v5
  vaddubm v11, v4, v5
  blr
  #_ REGISTER_OUT v6 [80000001, 7FFFFFFF, 00000012, FFFFFFF4]
  #_ REGISTER_OUT v7 [7FFFFFFF, 80000000, 00000012, FFFFFFF4]
  #_ REGISTER_OUT v8 [7FFFFFFD, 80000001, 0000000E, FFFFFFEC]
  #_ REGISTER_OUT v9 [1FFFFFFF, 00000001, 00000004, 0FFFFFFF]
  #_ REGISTER_OUT v10 [1FFFFFFF, FFFFFFFF, 00000004, FFFFFFFF]
  #_ REGISTER_OUT v11 [7FFFFF01, 7FFFFFFF, 00000012, FFFFFFF4]

test_cov_vcfux_vrefp_vrsqrtefp:
  # Unsigned int -> float with scale 2^-1 (vcfux ..., 1), exact power-of-2 vrefp & vrsqrtefp
  #_ REGISTER_IN v4 [00000002, 00000008, 00000020, 00000000]
  #_ REGISTER_IN v5 [3F800000, 40000000, 40800000, 41800000]
  vcfux v6, v4, 1
  vrefp v7, v5
  vrsqrtefp v8, v5
  blr
  #_ REGISTER_OUT v6 [3F800000, 40800000, 41800000, 00000000]
  #_ REGISTER_OUT v7 [3F800000, 3F000000, 3E800000, 3D800000]
  #_ REGISTER_OUT v8 [3F800000, 3F3504F3, 3F000000, 3E800000]

test_cov_vspltw128_vmrghw128_vcmpgtfp:
  # vspltw128, vmrghw128, vcmpgtfp, vcmpgtfp128
  #_ REGISTER_IN v4 [3F800000, 40000000, 40400000, 40800000]
  #_ REGISTER_IN v5 [40000000, 3F800000, 40800000, 40400000]
  vspltw128 v0, v4, 2
  vmrghw128 v1, v4, v5
  vcmpgtfp v2, v4, v5
  vcmpgtfp128 v3, v4, v5
  blr
  #_ REGISTER_OUT v0 [40400000, 40400000, 40400000, 40400000]
  #_ REGISTER_OUT v1 [3F800000, 40000000, 40000000, 3F800000]
  #_ REGISTER_OUT v2 [00000000, FFFFFFFF, 00000000, FFFFFFFF]
  #_ REGISTER_OUT v3 [00000000, FFFFFFFF, 00000000, FFFFFFFF]

test_cov_vmaddfp128_vmaddcfp128:
  # vmaddfp128 vD, vA, vB, vD -> vD = vA * vB + vD
  # vmaddcfp128 vD, vA, vD, vB -> vD = vA * vD + vB
  #_ REGISTER_IN v0 [3F000000, 3F000000, 3F000000, 3F000000]
  #_ REGISTER_IN v1 [3F000000, 3F000000, 3F000000, 3F000000]
  #_ REGISTER_IN v4 [3F800000, 40000000, 40400000, 40800000]
  #_ REGISTER_IN v5 [40000000, 3F800000, 40800000, 40400000]
  vmaddfp128 v0, v4, v5, v0
  vmaddcfp128 v1, v4, v1, v5
  blr
  #_ REGISTER_OUT v0 [40200000, 40200000, 41480000, 41480000]
  #_ REGISTER_OUT v1 [40200000, 40000000, 40B00000, 40A00000]

test_cov_vsel128_vperm128:
  # vsel128 vD, vA, vB (mask is vD -> bit=0 takes vA, bit=1 takes vB)
  # vperm128 vD, vA, vB, vC (vC in v0..v3)
  #_ REGISTER_IN v0 [00000000, FFFFFFFF, 00000000, FFFFFFFF]
  #_ REGISTER_IN v3 [00010203, 14151617, 08090A0B, 1C1D1E1F]
  #_ REGISTER_IN v4 [3F800000, 40000000, 40400000, 40800000]
  #_ REGISTER_IN v5 [40000000, 3F800000, 40800000, 40400000]
  vsel128 v0, v4, v5, v0
  vperm128 v1, v4, v5, v3
  blr
  #_ REGISTER_OUT v0 [3F800000, 3F800000, 40400000, 40400000]
  #_ REGISTER_OUT v1 [3F800000, 3F800000, 40400000, 40400000]
