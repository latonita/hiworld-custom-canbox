# Functional-equivalence verification harnesses

These are the ad-hoc emulation harnesses the reconstruction agents used to prove each
rebuilt module behaves **identically to the stock machine code** of `2782-H1N4LNF30A-230427`
(byte-identity is impossible here — the vendor used Keil armcc; see `../../REBUILD.md`).

Method: load the stock function and the GCC-compiled rebuilt function into a Unicorn ARM
emulator on identical random RAM/registers/inputs, run both, and compare all 24 KB of SRAM
plus the ordered list of external (HAL/cross-module) calls and their arguments.

Results reported by the agents (all zero mismatches):
- **CAN** (`canre/difftest.py`): 15,609 runs, every ID 0x000–0x7FF on each platform.
- **UART**: ~65,000 random cases + full settings (id 00–FF) and TX slot×state×profile sweeps;
  all 14 data tables matched the image byte-for-byte.
- **Core** (`emu.py`, `emu3.py`): 24 tests incl. `writeStatusLines`, `keypad::service`,
  `defaultsAndStateInit`, the TIM2 ISR, and start-up RAM evolution; init/task order matched.

These scripts reference stock addresses and were run from a scratch tree; they are kept here as
the verification record, not as a turnkey suite. HAL bodies were stubbed; real-hardware/bench
validation is the remaining step.
