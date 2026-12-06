# FPSCR rounding mode round-trip and arithmetic checks (catches ARM64 HostToGuest RU/RD swap)

test_fpscr_rn_round_up:
  # Set RN = 2 (+Inf): 1.0 + 2^-53 rounds UP to 1.0 + 2^-52
  #_ REGISTER_IN f2 0x3FF0000000000000
  #_ REGISTER_IN f3 0x3CA0000000000000
  #_ REGISTER_IN f5 0x0000000000000002
  mtfsf 0xFF, f5
  fadd f7, f2, f3
  blr
  #_ REGISTER_OUT f7 0x3FF0000000000001
  #_ REGISTER_OUT fpscr 0x2

test_fpscr_rn_round_down:
  # Set RN = 3 (-Inf): 1.0 + (-2^-53) rounds DOWN to 1.0 - 2^-53 (0x3FEFFFFFFFFFFFFF)
  #_ REGISTER_IN f2 0x3FF0000000000000
  #_ REGISTER_IN f3 0xBCA0000000000000
  #_ REGISTER_IN f5 0x0000000000000003
  mtfsf 0xFF, f5
  fadd f7, f2, f3
  blr
  #_ REGISTER_OUT f7 0x3FEFFFFFFFFFFFFF
  #_ REGISTER_OUT fpscr 0x3

test_fpscr_rn_partial_mask:
  # Preserve RN=2 across a partial mtfsf that does NOT modify field 7 (fm = 0x80)
  #_ REGISTER_IN f5 0x0000000000000002
  #_ REGISTER_IN f6 0x0000000000000000
  mtfsf 0xFF, f5
  mtfsf 0x80, f6
  blr
  #_ REGISTER_OUT fpscr 0x2
