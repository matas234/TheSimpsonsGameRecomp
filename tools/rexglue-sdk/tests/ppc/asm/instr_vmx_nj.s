# VMX / VMX128 Non-Java (VSCR[NJ]=1) denormal flush regression tests (T1).
# Xenon runs VMX floating-point in Non-Java mode: subnormal inputs are treated
# as zero (DAZ) and subnormal outputs are flushed to zero (FTZ).

test_vmx_nj_vaddfp_denormal_inputs:
  # Lane 0: +2^-127 (00400000) + 0.0 -> flushed to +0.0 (00000000)
  # Lane 1: -2^-127 (80400000) + 0.0 -> flushed to +0.0 (00000000)
  # Lane 2: +2^-149 (00000001) + 1.0 (3F800000) -> 1.0 (3F800000)
  # Lane 3: +2^-126 (00800000, smallest normal) + 0.0 -> +2^-126 (00800000)
  #_ REGISTER_IN v4 [00400000, 80400000, 00000001, 00800000]
  #_ REGISTER_IN v5 [00000000, 00000000, 3F800000, 00000000]
  vaddfp v3, v4, v5
  blr
  #_ REGISTER_OUT v3 [00000000, 00000000, 3F800000, 00800000]

test_vmx_nj_vsubfp_denormal_output:
  # Lane 0: (1.5 * 2^-126 = 00C00000) - (1.0 * 2^-126 = 00800000) = 2^-127 -> FTZ +0.0
  # Lane 1: (1.0 * 2^-126 = 00800000) - (1.5 * 2^-126 = 00C00000) = -2^-127 -> FTZ -0.0
  # Lane 2: 2.0 - 1.0 = 1.0 (normal)
  # Lane 3: +2^-127 (00400000) - 0.0 -> DAZ +0.0
  #_ REGISTER_IN v4 [00C00000, 00800000, 40000000, 00400000]
  #_ REGISTER_IN v5 [00800000, 00C00000, 3F800000, 00000000]
  vsubfp v3, v4, v5
  blr
  #_ REGISTER_OUT v3 [00000000, 80000000, 3F800000, 00000000]

test_vmx_nj_vmulfp128_denormal_output:
  # Lane 0: 2^-126 (00800000) * 0.5 (3F000000) = 2^-127 -> FTZ +0.0
  # Lane 1: -2^-126 (80800000) * 0.5 (3F000000) = -2^-127 -> FTZ -0.0
  # Lane 2: 2^-127 (00400000, denormal) * 4.0 (40800000) -> DAZ -> +0.0
  # Lane 3: 2^-126 (00800000) * 2.0 (40000000) = 2^-125 (01000000, normal)
  #_ REGISTER_IN v4 [00800000, 80800000, 00400000, 00800000]
  #_ REGISTER_IN v5 [3F000000, 3F000000, 40800000, 40000000]
  vmulfp128 v3, v4, v5
  blr
  #_ REGISTER_OUT v3 [00000000, 80000000, 00000000, 01000000]

test_vmx_nj_vmaddfp_denormal_io:
  # Lane 0: 2^-126 (00800000) * 0.5 (3F000000) + 0.0 -> FTZ +0.0
  # Lane 1: 2^-127 (00400000, denormal) * 8.0 (41000000) + 0.0 -> DAZ -> +0.0
  # Lane 2: 2.0 * 3.0 + 2^-127 (denormal) -> 6.0 (40C00000)
  # Lane 3: 2^-126 (00800000) * 2.0 (40000000) + 2^-126 (00800000) = 3 * 2^-126 (01400000)
  #_ REGISTER_IN v4 [00800000, 00400000, 40000000, 00800000]
  #_ REGISTER_IN v5 [3F000000, 41000000, 40400000, 40000000]
  #_ REGISTER_IN v6 [00000000, 00000000, 00400000, 00800000]
  vmaddfp v3, v4, v5, v6
  blr
  #_ REGISTER_OUT v3 [00000000, 00000000, 40C00000, 01400000]
