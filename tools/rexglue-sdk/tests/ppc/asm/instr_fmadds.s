test_fmadds_1:
  #_ REGISTER_IN f1 0.0
  #_ REGISTER_IN f2 5.0
  #_ REGISTER_IN f3 5.0
  #_ REGISTER_IN f4 0.0
  fmadds f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 25.0
  #_ REGISTER_OUT f2 5.0
  #_ REGISTER_OUT f3 5.0
  #_ REGISTER_OUT f4 0.0

test_fmadds_2:
  #_ REGISTER_IN f1 0.0
  #_ REGISTER_IN f2 5.0
  #_ REGISTER_IN f3 0.0
  #_ REGISTER_IN f4 15.0
  fmadds f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 15.0
  #_ REGISTER_OUT f2 5.0
  #_ REGISTER_OUT f3 0.0
  #_ REGISTER_OUT f4 15.0

test_fmadds_3:
  #_ REGISTER_IN f1 0.0
  #_ REGISTER_IN f2 5.0
  #_ REGISTER_IN f3 5.0
  #_ REGISTER_IN f4 15.0
  fmadds f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 40.0
  #_ REGISTER_OUT f2 5.0
  #_ REGISTER_OUT f3 5.0
  #_ REGISTER_OUT f4 15.0

test_fmadds_4:
  #_ REGISTER_IN f1 0.0
  #_ REGISTER_IN f2 9999.99
  #_ REGISTER_IN f3 9999.99
  #_ REGISTER_IN f4 9999.99
  fmadds f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 100009800.0
  #_ REGISTER_OUT f2 9999.99
  #_ REGISTER_OUT f3 9999.99
  #_ REGISTER_OUT f4 9999.99

test_fmadds_no_double_rounding:
  # Single-precision inputs where double(float(fma(a,c,b))) double-rounds:
  # a = 1 + 2^-23, c = 1 - 2^-23, b = 2^24 + 2.0
  # Exact: 2^24 + 3.0 - 2^-46 -> rounds DOWN to 2^24 + 2.0 (0x4170000020000000).
  # Double-rounded: rounds to midpoint 2^24 + 3.0 in f64, then EVEN 2^24 + 4.0 (0x4170000040000000).
  #_ REGISTER_IN f2 0x3FF0000020000000
  #_ REGISTER_IN f3 0x3FEFFFFFC0000000
  #_ REGISTER_IN f4 0x4170000020000000
  fmadds f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0x4170000020000000
