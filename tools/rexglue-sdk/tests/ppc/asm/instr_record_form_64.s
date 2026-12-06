# Record-form CR0 tests under Xbox 360 32-bit mode (MSR[SF]=0).
# Per PowerISA 2.02 Book I §3.3.1 and tools/bench/oracle_disputes.md (Dispute 2),
# when MSR[SF]=0 all record-form instructions set CR0 from the low 32 bits (s32).
# CR0 bits: LT=0x8, GT=0x4, EQ=0x2, SO=0x1

test_record_form_64_add_low_zero:
  #_ REGISTER_IN r4 0x0000000100000000
  #_ REGISTER_IN r5 0x0000000000000000
  add. r3, r4, r5
  blr
  #_ REGISTER_OUT r3 0x0000000100000000
  #_ REGISTER_OUT cr0 0x2

test_record_form_64_add_low_gt:
  #_ REGISTER_IN r4 0xFFFFFFFF00000001
  #_ REGISTER_IN r5 0x0000000000000000
  add. r3, r4, r5
  blr
  #_ REGISTER_OUT r3 0xFFFFFFFF00000001
  #_ REGISTER_OUT cr0 0x4

test_record_form_64_and_low_lt:
  #_ REGISTER_IN r4 0x0000000080000000
  #_ REGISTER_IN r5 0x00000000FFFFFFFF
  and. r3, r4, r5
  blr
  #_ REGISTER_OUT r3 0x0000000080000000
  #_ REGISTER_OUT cr0 0x8

test_record_form_64_rldicl_low_zero:
  #_ REGISTER_IN r4 0x0000000100000000
  rldicl. r3, r4, 0, 0
  blr
  #_ REGISTER_OUT r3 0x0000000100000000
  #_ REGISTER_OUT cr0 0x2

test_record_form_64_mulld_low_lt:
  #_ REGISTER_IN r4 0x0000000080000000
  #_ REGISTER_IN r5 0x0000000000000001
  mulld. r3, r4, r5
  blr
  #_ REGISTER_OUT r3 0x0000000080000000
  #_ REGISTER_OUT cr0 0x8

test_record_form_64_divd_low_zero:
  #_ REGISTER_IN r4 0xFFFFFFFF00000000
  #_ REGISTER_IN r5 0x0000000000000001
  divd. r3, r4, r5
  blr
  #_ REGISTER_OUT r3 0xFFFFFFFF00000000
  #_ REGISTER_OUT cr0 0x2
