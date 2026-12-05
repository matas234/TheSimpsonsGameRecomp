# lwarx / stwcx. reservation semantics tests

test_reservation_stwcx_without_lwarx:
  # stwcx. without any prior lwarx MUST fail (cr0.eq = 0) and leave memory untouched
  #_ MEMORY_IN 10001200 00000000
  #_ REGISTER_IN r4 0x10001200
  #_ REGISTER_IN r5 0x12345678
  stwcx. r5, r0, r4
  blr
  #_ REGISTER_OUT cr0 0x0
  #_ MEMORY_OUT 10001200 00000000

test_reservation_lwarx_stwcx_match:
  # Matching lwarx + stwcx. succeeds (cr0.eq = 1 -> cr0 = 0x2) and stores value
  #_ MEMORY_IN 10001210 11223344
  #_ REGISTER_IN r4 0x10001210
  #_ REGISTER_IN r5 0xAABBCCDD
  lwarx r3, r0, r4
  stwcx. r5, r0, r4
  blr
  #_ REGISTER_OUT r3 0x0000000011223344
  #_ REGISTER_OUT cr0 0x2
  #_ MEMORY_OUT 10001210 AABBCCDD

test_reservation_second_stwcx_fails:
  # First stwcx. consumes the reservation; second stwcx. MUST fail (cr0 = 0x0)
  #_ MEMORY_IN 10001220 00000001
  #_ REGISTER_IN r4 0x10001220
  #_ REGISTER_IN r5 0x00000002
  #_ REGISTER_IN r6 0x00000003
  lwarx r3, r0, r4
  stwcx. r5, r0, r4
  stwcx. r6, r0, r4
  blr
  #_ REGISTER_OUT r3 0x0000000000000001
  #_ REGISTER_OUT cr0 0x0
  #_ MEMORY_OUT 10001220 00000002

test_reservation_mismatched_address_fails:
  # lwarx at addr A followed by stwcx. at addr B MUST fail (cr0 = 0x0)
  #_ MEMORY_IN 10001230 11111111 11111111
  #_ REGISTER_IN r4 0x10001230
  #_ REGISTER_IN r5 0x10001234
  #_ REGISTER_IN r6 0x99999999
  lwarx r3, r0, r4
  stwcx. r6, r0, r5
  blr
  #_ REGISTER_OUT r3 0x0000000011111111
  #_ REGISTER_OUT cr0 0x0
  #_ MEMORY_OUT 10001230 11111111 11111111
