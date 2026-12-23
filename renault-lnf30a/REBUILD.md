# Renault LNF30A — byte-identical rebuild

Goal: source that compiles to a **byte-identical** `2782-H1N4LNF30A-230427.app.bin`, shipped as `.iap`
through the stock IAP bootloader — the same approach as the Jeep `H1N4JPF20A` rebuild one directory up.
The spec is [`ANALYSIS.md`](ANALYSIS.md) (CAN decode, UART, scheduler, data tables, dead code).

This box shares the **H1N4 BSP** with the Jeep: the driver library at `0x080033CC–0x08007457` is the
Jeep library shifted by exactly `+0x28`, instruction-for-instruction. So most of the image is *reused*,
not rewritten.

## Status (2026-12-23)

| Phase | State |
|---|---|
| Ghidra RE + naming (263 funcs) | **done**, saved |
| Decode of everything (jump tables, data tables, dead code) | **done** — `ANALYSIS.md` + Appendix A |
| Tree scaffold (build system, HAL, linker, startup, services, reference) | **done** (this commit) |
| `app_config.hpp` (LNF30A identity/protocol) | **done** |
| `crt0.S` regenerated for the Renault preamble | **todo** (see below) |
| `ram_map.hpp` (S/T blocks, rings, param) | **todo** |
| Dialect: `main_loop`, CAN decode ×3, UART 5A A5, keypad, param | **todo** — the bulk |
| Build + diff-to-converge vs the reference image | **todo** |

The foundation is reused from the Jeep and is proven to produce byte-identical output; the remaining work
is the LNF30A **dialect** and then the iterative diff/converge loop.

## Tree layout

```
renault-lnf30a/
  ANALYSIS.md            the spec (authority for every byte of the dialect)
  REBUILD.md             this file
  reference/
    2782-H1N4LNF30A-230427.app.bin   the target image (diff against this)
  tools/                 build.py, verify_preamble.py, iaptool.py, iap_upload.py, generate/
  app/
    linker/app.ld        shared, unchanged
    startup/crt0.S       REGENERATE for the Renault preamble (see below), startup.c
    hal/                 shared BSP drivers (reused from the Jeep, +0x28 identical)
    include/app_config.hpp (LNF30A), ram_map.hpp (todo), n32l406_hw.h
    services/            scheduler, soft_clock, soft_timer, bytes, power, app_state (reused)
    logic/               the dialect — NEW, written against ANALYSIS.md
```

## What is reused from the Jeep (do not rewrite)

- **Build system** `tools/build.py` (+ `verify_preamble.py`, `iaptool.py`, `iap_upload.py`). xPack GCC
  15.2.1 via `../build-docker.ps1` for byte-identical bytes; native `D:/IDE/arm-none-eabi-gcc` for dev.
- **HAL** `app/hal/*` — the `+0x28` library. Several dead-but-present helpers (`memset`, bitfield
  extract, ASCII parsers, the CAN TX2-ring pair at `0x0800B150`–`B477`) are **byte-identical to the Jeep**
  (ANALYSIS.md A.4); keep them and link **without** `--gc-sections` on those units so they stay in the image.
- **Linker** `app/linker/app.ld`, **startup.c**, and the decode-independent **services**.

## What is new (the dialect, from ANALYSIS.md)

1. `crt0.S` — regenerate from *this* image. `tools/generate/gen_crt0.py` reads the bootloader vector
   table + the stock app for veneer targets/trap codes. Point it at `reference/2782-H1N4LNF30A-230427.app.bin`
   and the Renault trap fn (`fatal_error_reset` @ `0x08002E68`, vs the Jeep's `0x08002E64`). The 59 veneer
   slots stay at `0x0800202A..0x08002201`, entry at `0x08002202` (verified identical addresses).
2. `ram_map.hpp` — the S-block (`0x2000167A`), T-block (`0x200025CC`), the 100×16 CAN/UART rings, the
   0x60-byte param store, scheduler counters. Addresses in ANALYSIS.md §3.
3. `logic/main_loop` — init order + 8 ms / 1024 ms tasks + bus state machine + sleep (§4).
4. `logic/can_decode` — the three platform dispatchers (§6.2–6.4) and `ProcessCanDecodedState`, with the
   quirks in §6.6 and the radar/0x63D tables in Appendix A.2/A.4.
5. `logic/can_tx` + `logic/uart` — the 5A A5 parser/dispatcher (§5.1), the TX scheduler and the TX/RX
   tables (Appendix A.3), the `0x6F` settings handler (Appendix A.1), the frame templates.
6. `services/param_store` — 0x60-byte variant (§4.5).

## Build / converge loop

```
python tools/build.py                 # compile + link + objcopy + verify preamble (native)
../build-docker.ps1                    # byte-identical bytes (pinned xPack GCC 15.2.1)
python tools/diff_bin.py build/app.bin reference/2782-H1N4LNF30A-230427.app.bin   # (to add)
```

Reconstruct a subsystem → build → diff the `.bin` against the reference → fix the first divergence →
repeat. The preamble/veneer layout and the HAL converge first (they are reused); the dialect converges
region by region. The box is only flashed on the bench (FTDI@COM17 + Pico nRST) after the image matches,
and **never** the bootloader.

## Hard constraints (same as the Jeep — see ../CLAUDE.md)

- Never touch the bootloader `0x08000000–0x08001FFF`. App is `0x08002000+`; param page `0x0801F800` is the
  only flash written at runtime.
- The preamble is address-constrained: 59 veneers at `0x0800202A..0x08002201`, entry at `0x08002202`.
- The five IRQ handlers + `fatal_error_reset` are an ABI (exact `extern "C"` spelling).
- No `.init_array`; all state in `ram::AppRam` (`.bss`).
