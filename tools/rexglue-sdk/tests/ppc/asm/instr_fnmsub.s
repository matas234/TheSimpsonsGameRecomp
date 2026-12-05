# fnmsub / fnmsubs tests: finite negation and QNaN sign preservation per PowerISA

test_fnmsub_finite:
  #_ REGISTER_IN f2 3.0
  #_ REGISTER_IN f3 4.0
  #_ REGISTER_IN f4 5.0
  fnmsub f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 -7.0

test_fnmsub_pos_qnan:
  #_ REGISTER_IN f2 0x7FF8000000000001
  #_ REGISTER_IN f3 0x3FF0000000000000
  #_ REGISTER_IN f4 0x0000000000000000
  fnmsub f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0x7FF8000000000001

test_fnmsub_neg_qnan:
  #_ REGISTER_IN f2 0xFFF8000000000001
  #_ REGISTER_IN f3 0x3FF0000000000000
  #_ REGISTER_IN f4 0x0000000000000000
  fnmsub f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0xFFF8000000000001

test_fnmsubs_single_rounding:
  # -((1 + 2^-23)*(1 - 2^-23) - -(2^24 + 2)) -> -(2^24 + 2) = 0xC170000020000000
  #_ REGISTER_IN f2 0x3FF0000020000000
  #_ REGISTER_IN f3 0x3FEFFFFFC0000000
  #_ REGISTER_IN f4 0xC170000020000000
  fnmsubs f1, f2, f3, f4
  blr
  #_ REGISTER_OUT f1 0xC170000020000000
