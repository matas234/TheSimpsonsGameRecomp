# mtmsrd / mfmsr MSR[EE] (0x8000) interrupt-enable & nested lock tests

test_mtmsrd_non_r13_disable_and_restore:
  # Disabling interrupts via a non-r13 register (r4 = 0, EE=0) must enter lock
  # (so mfmsr reads 0), and restoring r5 = 0x8000 (EE=1) must release lock.
  #_ REGISTER_IN r4 0x00000000
  #_ REGISTER_IN r5 0x00008000
  mfmsr r6
  mtmsrd r4, 1
  mfmsr r7
  mtmsrd r5, 1
  mfmsr r8
  blr
  #_ REGISTER_OUT r6 0x0000000000008000
  #_ REGISTER_OUT r7 0x0000000000000000
  #_ REGISTER_OUT r8 0x0000000000008000

test_mtmsrd_nested_restore_keeps_lock:
  # Outer saves EE=0x8000 and disables via r13 (EE=0).
  # Inner saves EE=0, disables via r13, then restores EE=0 -> lock MUST remain held!
  # Outer finally restores EE=0x8000 -> lock is released.
  #_ REGISTER_IN r13 0x00000000
  mfmsr r4
  mtmsrd r13, 1
  mfmsr r5
  mtmsrd r13, 1
  mtmsrd r5, 1
  mfmsr r6
  mtmsrd r4, 1
  mfmsr r7
  blr
  #_ REGISTER_OUT r4 0x0000000000008000
  #_ REGISTER_OUT r5 0x0000000000000000
  #_ REGISTER_OUT r6 0x0000000000000000
  #_ REGISTER_OUT r7 0x0000000000008000
