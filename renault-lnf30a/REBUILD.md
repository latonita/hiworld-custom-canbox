# Renault LNF30A — functional-equivalent rebuild

A GCC/C++ reconstruction of the `2782-H1N4LNF30A-230427.app.bin` Renault Mégane Hiworld canbox APP
(Nations N32L406, Cortex-M4F), shipped as `.iap` through the stock IAP bootloader — the same approach
and standard as the Jeep `H1N4JPF20A` rebuild one directory up. The spec is [`ANALYSIS.md`](ANALYSIS.md).

## Goal: functional-equivalent, NOT byte-identical to the vendor image

The stock image was built with **Keil armcc/armlink**, not GCC: it carries the ARM C-library start-up
(`__main`/`__scatterload`/`__rt_entry`), armcc-style literal reloads, and `nop` landing pads. GCC cannot
reproduce that code body byte-for-byte, and no armcc is available here (the app is 51 KB, over Keil
MDK-Lite's 32 KB link cap). This is the **same limit the Jeep rebuild documents** for itself
(`../app/REBUILD.md` §7: *"a full byte match is unrealistic … target functional equivalence for the
rest"*) — its GCC build is not byte-identical to Jeep stock either.

So the target, like the Jeep's, is:
- **Byte-exact** for the address-constrained preamble/veneers (`0x08002000..0x08002209`) — enforced by
  `tools/verify_preamble.py` on every build.
- **Functionally equivalent** everywhere else — the rebuilt code produces the same CAN/UART behaviour and
  the same RAM evolution as the stock machine code, verified by emulation (see `test/emu/`).

## Status (2026-12-23) — builds, links, verifies

| Item | State |
|---|---|
| Ghidra RE + decode (jump tables, data tables, dead code) | **done** — `ANALYSIS.md` + Appendix A/B |
| `crt0.S` regenerated from the Renault image (6 real ISRs, correct trap codes) | **done**, byte-exact preamble |
| `app_config.hpp`, `ram_map.hpp` (Jeep `AppRam` + Renault absolute blocks `ram_blocks.hpp`) | **done** |
| CAN subsystem (driver + 3-platform decode + ISR) | **done**, emulation-verified (15,609 runs, 0 diff) |
| UART dialect (5A A5 framing, RX dispatch, TX scheduler, 0x6F settings, sequences) | **done**, emulation-verified (~65k cases, 0 diff) |
| Core (startup, main loop/scheduler, interrupts, param 0x60, keypad, board, power) | **done**, emulation-verified (24 tests, 0 diff) |
| **Full-tree build + link** | **PASS** — `build/jeep/app.bin` 24,224 B; preamble PASS; 0 integration issues |
| RAM overlap fix (`g_appRam` moved above the stock map to `0x20003028`) | **done** |
| On-hardware / bench validation | **pending** (needs the unit + FTDI/nRST rig) |
| `.iap` packaging | **pending** (needs a box-record-0 template / the stock `.iap`) |

Build it: `python tools/build.py` (native GCC) or `../build-docker.ps1`. Verification harnesses and
results are in `test/emu/` (`README.md` there).

## Tree layout

```
renault-lnf30a/
  ANALYSIS.md            the spec (authority); Appendix A = tables, Appendix B = rebuild corrections
  REBUILD.md             this file
  reference/             the stock .app.bin + the shared bootloader (diff/regen inputs)
  tools/                 build.py, verify_preamble.py, check_stubs.py, diff_bin.py, generate/, funcmap.tsv
  test/emu/              functional-equivalence emulation harnesses + results
  app/
    linker/app.ld        SRAM_APP moved to 0x20003028 (above the stock fixed RAM map)
    startup/crt0.S        regenerated for the Renault preamble; startup.c (stock scatter + .data/.bss)
    hal/                 shared BSP drivers (reused from the Jeep, +0x28 identical in the stock images)
    include/             app_config.hpp, ram_map.hpp, ram_blocks.hpp, n32l406_hw.h
    services/            can_bus, head_unit, param_store, board_io, power, + reused scheduler/soft_clock/
                         soft_timer/bytes/app_state
    logic/               can_decode, settings, periodic_tx, keypad, main_loop, interrupts(+_can/_uart),
                         misc_helpers
```

## RAM model

The dialect references the stock absolute SRAM addresses (literal pools) via `ram_blocks.hpp`; the
reused Jeep BSP services keep their state in the linker-placed `ram::AppRam` (`g_appRam`), which is moved
to `0x20003028+` so it does not collide with the stock fixed map (`0x20001000..0x20003028`). `startup.c`
reproduces the stock scatter (RLE + two zero-fills) for the fixed region **and** zeroes the relocated
`.bss`. Because the goal is functional-equivalence, `g_appRam` need not sit at stock addresses — only be
internally consistent, which the core emulation tests confirm.

## Remaining work

1. **Bench validation** on the unit (FTDI@COM17 + Pico nRST): flash the `.iap`, confirm boot handshake,
   CAN decode, UART frames, sleep/wake. Only after the owner's OK — never flash the bootloader.
2. **`.iap` packaging**: `tools/iaptool.py pack` needs a box record-0 (magic + key). Supply the stock
   Renault `.iap` as the template (set `REF_IAP`), or dump one from the box.
3. Optionally fold the per-function emulation harnesses into one reproducible suite under `test/emu/`.

## Hard constraints (same as the Jeep — see ../CLAUDE.md)

- Never touch the bootloader `0x08000000–0x08001FFF`. App is `0x08002000+`; param page `0x0801F800` is the
  only flash written at runtime.
- The preamble is address-constrained: 59 veneers at `0x0800202A..0x08002201`, entry at `0x08002202`.
- The six real IRQ handlers + `fatal_error_reset` are an ABI (exact `extern "C"` spelling).
