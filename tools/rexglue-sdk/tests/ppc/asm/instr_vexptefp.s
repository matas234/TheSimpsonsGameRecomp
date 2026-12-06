# vexptefp edge cases: NaN, +Inf, -Inf, overflow (>= 128), underflow (< -126), exact powers of 2

test_vexptefp_edges_1:
  # lane 0: +Inf (7F800000) -> +Inf (7F800000)
  # lane 1: -Inf (FF800000) -> +0.0 (00000000)
  # lane 2: 200.0 (43480000) -> +Inf (7F800000)
  # lane 3: -200.0 (C3480000) -> +0.0 (00000000)
  #_ REGISTER_IN v4 [7F800000, FF800000, 43480000, C3480000]
  vexptefp v3, v4
  blr
  #_ REGISTER_OUT v3 [7F800000, 00000000, 7F800000, 00000000]

test_vexptefp_edges_2:
  # lane 0: QNaN (7FC00000) -> QNaN (7FC00000)
  # lane 1: 128.0 (43000000) -> +Inf (7F800000)
  # lane 2: -127.0 (C2FE0000) -> +0.0 (00000000, flushed subnormal)
  # lane 3: -126.0 (C2FC0000) -> 2^-126 (00800000)
  #_ REGISTER_IN v4 [7FC00000, 43000000, C2FE0000, C2FC0000]
  vexptefp v3, v4
  blr
  #_ REGISTER_OUT v3 [7FC00000, 7F800000, 00000000, 00800000]

test_vexptefp_exact_ints:
  # lane 0: 0.0 -> 1.0 (3F800000)
  # lane 1: 1.0 -> 2.0 (40000000)
  # lane 2: -1.0 -> 0.5 (3F000000)
  # lane 3: 10.0 -> 1024.0 (44800000)
  #_ REGISTER_IN v4 [00000000, 3F800000, BF800000, 41200000]
  vexptefp v3, v4
  blr
  #_ REGISTER_OUT v3 [3F800000, 40000000, 3F000000, 44800000]
