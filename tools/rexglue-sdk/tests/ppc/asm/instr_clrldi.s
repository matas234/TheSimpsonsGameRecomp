test_clrldi_zero:
  # clrldi r3, r4, 0 (mb=0 -> full 64-bit mask, must not trigger 1ull << 64 UB)
  #_ REGISTER_IN r4 0xFEDCBA9876543210
  clrldi r3, r4, 0
  blr
  #_ REGISTER_OUT r3 0xFEDCBA9876543210

test_clrldi_32:
  #_ REGISTER_IN r4 0xFEDCBA9876543210
  clrldi r3, r4, 32
  blr
  #_ REGISTER_OUT r3 0x0000000076543210

test_clrldi_63:
  #_ REGISTER_IN r4 0xFEDCBA9876543211
  clrldi r3, r4, 63
  blr
  #_ REGISTER_OUT r3 0x0000000000000001

test_clrldi_dot_zero:
  #_ REGISTER_IN r4 0x0000000100000005
  clrldi. r3, r4, 0
  blr
  #_ REGISTER_OUT r3 0x0000000100000005
  #_ REGISTER_OUT cr0 0x4
