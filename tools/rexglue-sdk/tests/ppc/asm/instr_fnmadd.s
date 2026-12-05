# fnmadd / fnmadds tests: finite negation and QNaN sign preservation per PowerISA

test_fnmadd_finite:
  #_ REGISTER_IN f2 3.0
  #_ REGISTER_IN f3 4.0
  #_ REGISTER_IN f4 5.0
  fnmadd f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 -17.0

test_fnmadd_pos_qnan:
  # Positive QNaN must keep sign bit = 0 (not flipped to 0xFFF8...)
  #_ REGISTER_IN f2 0x7FF8000000000001
  #_ REGISTER_IN f3 0x3FF0000000000000
  #_ REGISTER_IN f4 0x0000000000000000
  fnmadd f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0x7FF8000000000001

test_fnmadd_neg_qnan:
  # Negative QNaN must keep sign bit = 1 (not flipped to 0x7FF8...)
  #_ REGISTER_IN f2 0xFFF8000000000001
  #_ REGISTER_IN f3 0x3FF0000000000000
  #_ REGISTER_IN f4 0x0000000000000000
  fnmadd f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0xFFF8000000000001

test_fnmadds_single_rounding:
  # -((1 + 2^-23)*(1 - 2^-23) + (2^24 + 2)) -> -(2^24 + 2) = 0xC170000020000000
  #_ REGISTER_IN f2 0x3FF0000020000000
  #_ REGISTER_IN f3 0x3FEFFFFFC0000000
  #_ REGISTER_IN f4 0x4170000020000000
  fnmadds f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0xC170000020000000

test_fnmadds_pos_qnan:
  #_ REGISTER_IN f2 0x7FF8000000000000
  #_ REGISTER_IN f3 0x3FF0000000000000
  #_ REGISTER_IN f4 0x0000000000000000
  fnmadds f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0x7FF8000000000000
