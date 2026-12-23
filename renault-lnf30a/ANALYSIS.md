# Renault Mégane Hiworld canbox — `2782-H1N4LNF30A-230427` firmware analysis

> **Work in progress.** Reverse-engineering notes for the Renault Mégane Hiworld canbox app, built
> toward an eventual **byte-identical source rebuild** (same approach as the Jeep `H1N4JPF20L`
> rebuild in this repo). This file is the human-readable summary; the authoritative function names
> live in the Ghidra project.

## 1. What this is

- **Chip:** Nations N32L406CBL7 (Cortex-M4F, Thumb-2, little-endian), same as the Jeep canbox.
- **Bootloader:** identical to the Jeep's (`0x08000000–0x08001FFF`, 8 KB) — the stock IAP bootloader.
  Already named in Ghidra (`HandleIapProtocol`, `ProgramFlashWord`, `EraseFlashPage`,
  `InitializeUsart2`, `SendUartByte`, `ReceiveUartByte`, `InitializeSystem`, …). **Not re-analyzed.**
- **App:** `2782-H1N4LNF30A-230427.app.bin`, 51 456 bytes, loaded at `0x08002000`. Version string
  `H1N4LNF30A-230427` at `0x0800B920`.
  - `2782` = Hiworld model/variant; `H1N4` = the shared BSP (same HAL/source tree as the Jeep,
    see [[n4-is-bsp-not-one-pcb]]); `LNF30A` = the car/protocol dialect token (Renault; the Jeep's is
    `JPF20`); `230427` = build date 2023-04-27.
- **Ghidra program:** `bootloader_0x08000000_8k.bin` (a merged bootloader+app image), base
  `0x08000000`, 292 functions total. App functions span `0x08002000–0x0800E47C` (~263 `FUN_*`).

## 2. Reference: the Jeep shares this BSP

The Jeep app (`H1N4JPF20A`) is the **same chip, bootloader and H1N4 BSP** and is fully decompiled and
cleanly rebuilt in this repo:

- Decompile: `reference/decompile/app/*.c` (`can.c`, `can_rx_decode.c`, `uart.c`, `tim.c`, `sys.c`,
  `flash.c`, `gpio.c`, `rcc.c`, `adc.c`, `dma.c`, `wwdg.c`, `core.c`, `misc.c`, `util.c`).
- Rebuild: `app/hal/*`, `app/services/*`, `app/logic/*`.

The HAL/scheduler/UART-framing/CAN-ring **backbone is near-identical**; the differences that matter are
the **car-specific CAN decode** and the **UART protocol dialect**. Naming here mirrors the rebuild.

## 3. Memory map (merged image)

| Region | Range | Contents |
|---|---|---|
| Bootloader | `0x08000000–0x08001FFF` | stock IAP bootloader (shared with Jeep), named |
| App | `0x08002000–~0x0800E900` | `LNF30A` application (this analysis) |
| Param page | `0x0801F800–0x0801FFFF` | runtime config (the only flash the app writes) |

Key RAM (SRAM `0x20000000`):

| Address | Contents |
|---|---|
| `0x2000167A` | **`S`** — vehicle-state block (CAN decode → UART TX) |
| `0x200025CC` | **`T`** — source of UART frame `0x1A` (speed/gear/rpm/steering) |
| `0x200013AC` | UART TX/RX ring + buffers |
| `0x20001902` / `0x20001F42` | CAN RX ring / CAN TX ring (100 × 16 B each) |
| `0x200012A8` / `0x20001320` | param-store live copy / shadow (0x60 bytes) |
| `0x20001114` | scheduler ms counter; div-flags at `0x20001118–21` |
| `0x20001149` / `0x2000114A` | bus state (0 sleep / 1 waiting / 2 active) / sleep timer (100 ms units) |

---

## 4. Firmware structure: entry, scheduler, power

### 4.1 Entry & init

The app has **no vector table of its own** — it runs on the bootloader's, whose vectors point to stubs
at `0x0800202A–0x08002200`; the real app is entered through the veneer at `0x08002202` (identical
constraint to the Jeep's `crt0.S`). Startup: `image_entry@0x08002000` → `call_main@0x0800220A` →
`main_loop@0x0800B478`. Unused vectors go to `fatal_error_reset(code)` (stores the code at
`0x20001003`, forces a WWDG reset).

Init order in `main_loop`: `param_page_load_0801F800` → delay 100 ms → `tim2_sched_nvic_init` →
delay 100 ms → `wwdg_init` → `sys_soft_clock_init` → `gpio_static_init_a` → `can_bus_init_500k`
(also runs `param_defaults_and_state_init`) → `keypad_matrix_init` → `UartInitAndLoadVersion` (38400) →
set `0x20001278 = 300`, enable IRQs.

- **Clocks:** no PLL setup in the app path — it runs on the **bootloader's clock**; APB1/APB2 both /4.
  `TIM2` prescaler 7, period 4000 → **1 ms tick** (soft clock confirms).
- **CAN:** single peripheral, 500 kbit/s, **no autobaud** (the Jeep has autobaud — a real difference).

### 4.2 Scheduler

ms counter `0x20001114`; div-flags `0x20001118–0x20001121` cover /4…/2048, but **only /8 (8 ms) and
/1024 are used**.

**8 ms task** (in order): `status_bit_change_detect` → `keypad_service` → `can_tx_ring_drain` (≤10
frames) → **`can_bus_state_machine` @0x0800b4ce — CAN decode** → `gpio_write_status_lines` →
**`UartRxTxService` @0x0800b4d6 — UART RX+TX**.

Inside `can_bus_state_machine@0x080075A0`: `DispatchCanRxByVariant@0x0800a148` runs every pass;
`ProcessCanDecodedState@0x0800a216` runs only in bus state 2.

**1024 ms task:** `param_page_save_0801F800` (erases+rewrites only changed bytes) and an idle counter at
`0x20001178` — after 3600 passes (~61 min) it sets `S[0].7`, which lets the latched ACC output drop
once CAN ACC is off.

**TIM2 ISR (`tim2_isr_scheduler_tick@0x08002F64`):** 1 ms base; 10 ms hook (buzzer phase, keypad
timers); 100 ms hook (soft clock, `can_bus_timeout_tick_100ms`).

ISRs (6, created during analysis): `can_rx_isr@0x08002F24`, `exti9_5_isr_can_wake_reset@0x08002F30`,
`tim2_isr_scheduler_tick@0x08002F64`, `tim3_isr_ack_only@0x08002FDE`, `usart2_isr@0x08003024`,
`exti15_10_isr_acc_wake_reset@0x08003032`.

### 4.3 Bus state machine & sleep

State `0x20001149`: 0 sleep-request, 1 waiting, 2 active (active = `S[0].0`, the resolved ACC output).
Timer `0x2000114A` (100 ms units): 10 s at boot, 1 s on entering state 1/2, 3 s after leaving 2; all
three RX decoders reload it to 3 s, so bus traffic delays sleep. `power_enter_stop_until_wake@0x0800331A`
puts the transceiver in standby, pins in sleep config, turns off ADC/USART2/WWDG clock, enters STOP, and
wakes on **PA11 (ACC) rising** or **PB8 (CAN RX) falling** → MCU reset (it does not resume).

### 4.4 GPIO pin map

| Pin | Dir | Use |
|---|---|---|
| PA6 | out | CAN transceiver standby (0 normal / 1 standby) |
| PB8 / PB9 | CAN | RX / TX |
| PA2 / PA3 | USART2 | head unit |
| PA11 | in | hardwired ACC + wake source |
| PB6 | out | ACC output = `S[0].0` |
| PA12 + PB4 | out | reverse / camera (inf) — set from `S[0].2/.4` or `S[0x6D]` |
| PA9 | out | illumination (inf) = `S[0].1` |
| PA10 | out | park/brake (inf) = `S[0].3` |
| PB7 + PB14 | out | parking buzzer (inf) — pulsed from radar bytes |
| PB0,PB1,PA4,PA5 | out | key-matrix drive |
| PB11,PA7,PA1 | in | key-matrix read |

**Keypad:** 3×3 matrix + a 3-contact rotary (looks like the Renault column stalk, inf); short/long/release
events sent via `UartTxSendKeyFrame11`; rotary blanked ~2.4 s after ACC on. **Buzzer:** tone from
`min(S[0x50..53,55..57])` (skips `0x54`): 4 = continuous, 3/2/0-1 = ~0.5/0.8/1.2 s, ≥5 = silent.

### 4.5 Param store

0x60 bytes at `0x0801F800` (one byte per 32-bit word); live copy `0x200012A8`, shadow `0x20001320`;
rewritten only on change, checked every 1024 ms. HU setting `0x1F` clears `[6]` and reloads defaults =
factory reset.

| Offset | Meaning |
|---|---|
| `[4]` | car model code `0x11–0x1C` (default `0x1A`; out-of-range → `0x1A`) |
| `[6]` | valid marker `0xAA` (else reload defaults) |
| `[7]` | flag (default 1) → `S[0x134].7`; set by HU setting `0x1A` (platforms 3 & 6) |
| `[0x10..17]` | saved copy of `0x20001214` for CAN TX `0x5C0` (default `40 20 E0 FC 00 14 E0 00`) |
| `[0x30..37]` | saved copy of `0x2000122C` (default 0; 7 loaded, 8 saved) |
| `[0x38..3F]` | saved copy of `0x200017A6` (default 0; gates platform-5 CAN TX slots) |

## 4.5 The "platform" model (3 / 5 / 6) — read this first

This firmware is **three canboxes in one**. At run time it detects which Renault/PSA body-CAN layout
the car uses and routes everything through one of three variants. Detection is CAN-driven (platform 3
is the default; seeing `0x46C` switches to **5**, seeing `0x558` switches to **6**), and the chosen
number is reported to the head unit in the high nibble of `S[8]`.

- **Platform 5** — CAN `0x46C` seen → `S[5].4` set.
- **Platform 6** — CAN `0x558` seen → `S[5].6` set.
- **Platform 3** — default.

Each platform has its **own CAN decoder and its own CAN-TX set**, and the UART `0x6F` settings map to
different outgoing CAN IDs per platform. Signals, IDs and bit positions below are therefore grouped by
platform. (Signal names marked **(inf)** are inferred from how the value is used or from the Jeep
firmware; nothing is verified against a real car or log yet.)

Shared RAM:
- **`S = 0x2000167A`** — the vehicle-state block (CAN decode writes it; UART TX reads it).
- **`T = 0x200025CC`** — the source block for UART frame `0x1A` (speed/gear/rpm/steering).

## 5. UART protocol to the head unit

**Port:** USART2, 38400 baud. **Framing:** `5A A5 | LEN | CMD | payload[LEN] | CKS` — note this is
`5A A5`, **not** the Jeep's `AA 55`; this firmware never parses or sends `AA 55`.
- `LEN` counts payload only; RX requires `LEN < 0x92`.
- `CKS = (LEN + CMD + Σpayload − 1) & 0xFF` (equivalently the sum including the `5A A5` magic, since
  `0x5A + 0xA5 = 0xFF`).
- RX/TX ring + buffers at `0x200013AC`. Every valid HU→box frame except `FE/FF` is ACKed with
  `5A A5 01 FF <cmd> <cks>`. **Ring bug to preserve for byte-identity:** indices are bytes but the code
  treats the ring as modulo 400, so it actually wraps at 256 and the "bytes available" count is wrong
  across the wrap.
- Driving tables: TX table `0x0800E608` (12 entries, 12 bytes each: `cmd,len,pad16,data*,shadow*`),
  RX table `0x0800E698` (6 entries), a second 1-entry TX table `0x0800E6E0` (cmd `0x1A`).

### 5.1 Head unit → box

Dispatcher `UartRxDispatchCommand@0x0800b5a6`; CMD **and** LEN must both match the RX table.

| CMD | LEN | Meaning / action |
|---|---|---|
| `0x24` | 2 | **Car type.** `p0` = type, stored at param shadow `0x200012A8+4`, fed to `car_model_apply_feature_flags`. Feature flags exist for types `12,13,15,16,18,19,1B,1C`; invalid → default `1A`. Echoed back in frame `0x26`. |
| `0x6A` | 3 | **Request a frame:** `p1=1, p2=CMD` to send now (`UartTxSelectNextSlot`). (Asking for `1A` only sets an unused flag.) |
| `0x6F` | 4 | **Vehicle setting:** `p0`=id, `p1`=value. Mapped to CAN TX per platform (see §5.3). |
| `0x9A` | 2 | **Language:** `p1`=1..0x29 → table `0x0800E764` → CAN `0x5BD` byte 5. |
| `0x1B` | 4 | `p1=2` sends a one-shot CAN (`0x526` P5 / `0x318` P6 / `0x433` P3). Likely **trip reset** (inf). |
| `0xF2` | 2 | Platform 6 only: `p0=10, p1=5/6/7/8` → CAN `0x408` byte1 = `60/80/20/40`. Meaning unknown. |
| `0xFC` | 9 | **Factory test / handshake.** Needs `p0,p1=3F F3` and `p6,p7=3A A3`. `p2,p3=F1 01` = handshake; `p2=FA, p3=0..3` = GPIO loopback test. Reply = CMD `0xFD`, result in `p5`. |
| `0xFF` | — | HU ACK of the frame named in `p0` (no retries, so no real effect). |
| `0xE0` | — | **IAP entry (probable):** writes `0xAA` to `0x20000FF0`, waits 200 ms, resets via WWDG. |
| `0x81` | — | ACK only. |

### 5.2 Box → head unit (state frames)

| CMD | LEN | Source | Content |
|---|---|---|---|
| `0x11` | 10 | `S+00` | `b0`: bit0 ACC, bit1 illumination, bit2 reverse, bit3 handbrake (inf), bit5 = setting `1A`. `b2/b3` key code/state. `b6:b7` steering (bit15 = direction). `b8` platform. `b9` car type. |
| `0x12` | 10 | `S+0D` | `b2` = doors, bits 7..3 (order FL FR RL RR trunk, from PSA docs). Rest = "CAN ID seen" flags. |
| `0x13` | 10 | `S+19` | `b8/b9` two signed values ≈ ±30, `FF`=invalid (possibly inclinometer). |
| `0x14` | 14 | `S+23` | Trip data (CAN `0x5B9`/`0x314`). Units unverified. |
| `0x18` | 10 | `S+31` | `b6..b9` feature-enable bits per car type; `b9.0` = CAN RX seen. |
| `0x21` | 2 | `S+88` | Panel key code/state (CAN `0x63D`/`0x63E`). |
| `0x26` | 2 | `S+85` | Car-type echo. |
| `0x31` | 12 | `S+43` | **Climate:** `b0` flags, `b4` airflow mode, `b5` fan, `b6/b7` temps (`FE`=LO, `FF`=HI), `b11` outside temp (inf). |
| `0x41` | 12 | `S+50` | **Park sensors:** `b0-3` rear + `b4-7` front zones (1..4, `FF`=none), `b8` show-flag, `b9=EA` when valid. |
| `0x61` | 12 | `S+12C` | Current vehicle settings (mostly platform-5 CAN). |
| `0xE8` | 7 | `S+6C` | **Camera:** `b1` view 5..8, `b3` active (CAN `0x410`). |
| `0xF0` | 17 | `S+74` | Version string. |
| `0x1A` | 12 | `T=0x200025CC` | `b0` update bits; `b1` ACC/reverse; `b2` turn/hazard; `b3-4` speed; `b5` gear `1..4=P/N/R/D` (inf); `b6-7` steering; `b9-10` rpm (CAN `0x186`). **Platforms 5 and 6 never fill speed/gear/rpm/turn** — only platform 3 does. |

### 5.3 TX scheduler

`UartRxTxService@0x0800bca2` runs every **8 TIM2 ticks (~8 ms)** from the main loop. While TX is idle:
one queued ACK → every ~13th call (~104 ms) one table slot (a `0x6A` request first, else the next slot
whose payload differs from its shadow, round-robin over 12 slots) → if nothing changed, a rotating
refresh every ~11 slots, full sweep ~14 s. Frame `0x1A` is checked every ~96 ms and sent only on
change. Key frame `0x11` is emitted immediately by `UartTxSendKeyFrame11@0x0800ac98` (bypasses the
busy check, so it can pre-empt a frame in progress).

Functions: `UartRxParseFrames5AA5@0x0800b7ec`, `UartRxDispatchCommand@0x0800b5a6`,
`UartTxScheduler@0x0800bb20`, `UartTxBuildTableFrame@0x0800b986`, `UartTxSelectNextSlot@0x0800ba42`,
`UartTxBuildFrame1A@0x0800bdc8`, `UartInitAndLoadVersion@0x0800b564`,
`UartHandleHuSettingsPlatform3/5/6@0x0800c220/0x0800c82c/0x0800c680`.

## 6. CAN reception & decode

**Bus:** 500 kbit/s, normal mode (`can_bus_init_500k@0x08007474`), pins **PB8/PB9**, one accept-all
mask filter into FIFO0 (IRQ 54) — all ID filtering is in software. PA6 is probably transceiver standby.
TX continues for ~500 ticks after ACC off.

**Rings (100 × 16 bytes each):** RX at `0x20001902` (head `0x20001128`, tail `0x2000112C`), TX at
`0x20001F42` (head `0x20001130`, tail `0x20001134`). RX entry: `+0` idHi, `+2` idLo, `+5` dlc,
`+6..+13` = d0..d7. RX ISR `can_rx0_irq_push_ring@0x08002C10`.

**No per-ID handler functions and no `{id→handler}` table** — three large dispatchers use inline
compare trees. Routing:

```
main loop 0x0800b478
  → can_bus_state_machine@0x080075a0
    → DispatchCanRxByVariant@0x0800a148   (tests S[5])
        S[5].4 → DispatchCanPlatform5@0x0800d718
        S[5].6 → DispatchCanPlatform6@0x08008c94
        else   → DispatchCanPlatform3@0x08007a6c   (default)
    → ProcessCanDecodedState@0x0800a216   (only when link state == 2)
```
Each dispatch handles at most 20 frames per call, and only frames whose ID high-halfword is 0.

### 6.1 State block `S = 0x2000167A`

| Offset | Meaning |
|---|---|
| `S[0]` | b0 ACC out (PB6), b1 illumination (PA9), b2 reverse (PA12+PB4), b3 parking brake (PA10, inf), b4 forced camera, b6 ignition-off/latch-clear (inf) |
| `S[1]` | raw ignition/key byte |
| `S[B:C]` | steering: `S[B].7`=direction, magnitude clamped to `0x1518` (540.0° at 0.1°/unit) |
| `S[F]` | b7..b4 four doors, b3 boot |
| `S[23..30]` | trip computer |
| `S[43..4E]` | climate; `S[4E]` outside temp (inf) |
| `S[50..57]` | radar: 50-53 rear, 54-57 front (inf); `0xFF`=none |
| `S[6D]` | camera view |
| `S[88/89]` | panel button |
| `S[12C..137]` | vehicle settings read-back |
| `S[D,E,10..15]` | "ID seen" flags + source priority (a stronger ID suppresses the same signal from a weaker one) |

### 6.2 Platform 3 — `DispatchCanPlatform3@0x08007a6c`

| ID | Signal → storage |
|---|---|
| `002`,`0C2`,`0C6`,`0E1` | steering → `S[B:C]` (`0C2` forces low byte 0) |
| `17E` | gear P/R/N/D → `T[1B]`=1/3/2/4; reverse |
| `186` | rpm (inf) → `T[19:1A]` (`d0:d1 >> 3`) |
| `18D`,`212`,`55D` | reverse |
| `217` | speed (inf) → `T[15:16]` (`d2:d3 >> 4`) |
| `5D7` | speed → `T[15:16]` ((d0:d1/96)*10; ~4% high) |
| `350`,`35C`,`454`,`578` | ignition (various bits); `35C`/`454` also parking brake / doors |
| `454`,`458`,`5DE`,`60D`,`46A`-style | doors + boot |
| `44E`,`5DE`,`60D` | illumination |
| `4F8`,`5C5` | parking brake |
| `534`,`5C9` | outside temp (inf) → `S[4E]` |
| `5DE`,`60D` | turn signals (inf) → `T[1D]/T[1C]` |
| `5E9` | radar → `S[50]`,`S[53]`,`S[51/52]` |
| `646`→`0x314` | trip computer |
| `685` | `S[21]`,`S[22]` (centre 120, ±30; possibly inclinometer) |
| `699` | climate → `S[43..4A]` |
| `3B7` | key code `0x18` to HU |
| `3FA` | settings `S[136]`,`S[132]` |
| `404`,`5B8`,`5CE`,`46C`,`558` | seen-flag / platform-select only |
| `7FC`/`7FF` | factory GPIO/override tests |

### 6.3 Platform 6 — `DispatchCanPlatform6@0x08008c94`

| ID | Signal |
|---|---|
| `314`(/`646`) | trip: consumption `S[23]`, distance `S[27..29]`, fuel `S[2D]`, avg speed `S[25]` (all inf) |
| `31B` | climate (2-bit flag fields); `d0`→`S[20]` |
| `407` | as `685` |
| `410` | camera view 7/8/5/6 → `S[6D]` |
| `558` | illumination; doors; outside temp |
| `559` | key `0x18` |
| `578` | ignition |
| `58F` | wheel remote → key codes (vol±, roller) (inf) |
| `5A8` | reverse; boot; steering |
| `5E7` | radar front/rear |
| `63D` | panel buttons → `S[88]`/key codes; `3/83` toggles forced camera |
| `63E` | knob push → `S[88]`; rotation → key `0xD/0xE` |
| `534`,`548` | seen-flag only |

### 6.4 Platform 5 — `DispatchCanPlatform5@0x0800d718`

| ID | Signal |
|---|---|
| `0A8`,`17C` | steering (centre `0x2A00`) |
| `25B` | reverse |
| `46A` | illumination; doors; boot |
| `46C` | ignition (platform-5 marker) |
| `46E` | `d1` → `S[3F]` |
| `47F` | parking brake; settings `S[136]`,`S[12E]` |
| `404` | keys `0x10`/`0x7`; outside temp |
| `53D` | radar, 8 zones (3-bit each) |
| `5B9` | trip `S[23]`,`S[27..29]`,`S[25]` |
| `5C2` | climate (skipped if `S[4].6`) |
| `5B1` | `S[12C]`,`S[12D]`; possibly ambient light |
| `25E`,`337`,`418`,`46F`,`482`,`502`,`517`,`5F3` | settings read-back → `S[132]`,`S[135..137]` |
| `0A6`,`0A7`,`43C`,`43E` | seen-flag only |

### 6.5 Transmitted CAN IDs

All via `can_tx_enqueue@0x08007628`.

| Platform | Transmitted IDs |
|---|---|
| 3 | `0x433` (pulse), `0x5BD`, `0x665`; **radio-emulation** `0x558,0x568,0x578,0x58F` (only after both `0x60D` and `0x5B8` seen); `0x7FD` (test reply) |
| 6 | `0x408` (every 64 ticks, camera cmd in d1), `0x318` (pulse) |
| 5 | `0x3C7,0x526(dlc7),0x5BD,0x5C0,0x5CA,0x5E1(dlc7),0x5FB` — one slot each, gated by `S[38]` bits 0..6 |

### 6.6 Vendor quirks to reproduce for byte-identity

- `0x5C2`: `d0`→`S[49]` then `d1` overwrites the same byte; `S[4A]` never set (vendor bug).
- `0x0C2`: steering low byte hard-coded to 0.
- `0x63D`: the low-byte vs high-bit-set pairs are **not** symmetric — code `5`→panel `0x39` but
  `0x85`→panel `0x31`, **and** code `6`→key `0x07` but `0x86`→key `0x03`. Every other 0..8 pair matches.
  Full table in **Appendix A.2**.
- Both `tbb` jump tables are now fully decoded — **Appendix A**.

## 7. Toward a byte-identical rebuild

The end goal is source that compiles to a byte-identical `.app.bin` and ships as `.iap`, exactly as the
Jeep rebuild does. Preamble and veneer constraints are identical to the Jeep's
(`app/startup/crt0.S`, `tools/verify_preamble.py`).

**The HAL is almost free.** The driver library at `0x080033CC–0x08007457` is the **Jeep library shifted
by exactly `+0x28`**, instruction-for-instruction (confirmed by sequence match). So the rebuild reuses
the Jeep rebuild's `app/hal/*` and most of `app/services/*` near-verbatim; the new work is the `LNF30A`
**dialect**: the three CAN decoders, the CAN-TX sets, and the `5A A5` UART protocol.

**Differences from the Jeep to encode:**

| | Jeep `JPF20` | Renault `LNF30A` |
|---|---|---|
| UART magic | `AA 55` | `5A A5` |
| CAN | autobaud | fixed 500 kbit/s |
| Decoder | one path | **3 run-time platforms (3/5/6)** |
| Param store | 0x20 B | 0x60 B |
| CAN/UART rings | 50×16 | 100×16 |
| Pins | PB12 xcvr | PA6 xcvr, PB8/PB9 CAN |

**Rebuild gotchas noted during RE:**
- Ghidra merged a few functions that are two in the Jeep export (split point at `addr − 0x28`):
  `0x08006028` also holds `tim_deinit`, `0x08004C1E` also holds `FLASH_OB_routineA`, `0x0800352C`
  likely holds `adc_it_config`.
- Both `tbb` jump tables are decoded in **Appendix A**; the fixed data tables (frame templates,
  language map, UART TX/RX tables, scatter/RLE) are in **Appendix A.3** — embed them byte-for-byte.
- Reproduce the vendor bugs/quirks in §5 and §6.6 (ring wrap-at-256, `0x5C2` double-write, `0x0C2`
  zeroed low byte, `0x63D` 5/85 and 6/86 anomalies) or the image won't match.
- **Dead-but-present code must still be in the image** (Appendix A.4): ~12 functions with no caller
  (CAN TX2 ring pair, radar-zone converter + its own `tbb`, key-repeat sender, `memset`, bitfield
  extract, ASCII parsers) plus ~7 KB of unused HAL library in the gaps. Several are **byte-identical to
  the Jeep** image — reuse the Jeep source and link **without** dead-code elimination for those units.

## 8. Status & confidence

- **Done:** all 263 app functions named in Ghidra (0 `FUN_` left), each with a plate comment; program
  saved. Bootloader was already named and untouched.
- **Static only.** Nothing here is verified against a real car or a CAN log. CAN IDs, bit positions and
  storage are read from the decompile; signal *names* marked **(inf)** are inferred from usage or the
  Jeep firmware and may be wrong.
- **Naming style is mixed** in the Ghidra DB: the HAL/BSP uses `snake_case` (mirroring the Jeep export),
  the CAN/UART dialect uses `PascalCase`. Cosmetic — the C++ rebuild will use its own clean names.
- Stale Jeep-derived pointer labels (e.g. `PTR_g_can_rx_ring_head_08007a44`) are wrong here; use the
  literal RAM addresses in §3.

---

## Appendix A. Decoded jump tables & fixed data tables

Byte-for-byte authority for the rebuild (static analysis of `2782-H1N4LNF30A-230427.app.bin`).
Shadow/send-state words: `5BD` = `0x20001208`/`0x20001210`, `5C0` = `0x20001214`/`0x2000121C`,
`5FB` = `0x20001250`/`0x20001258`, `3C7` = `0x200011D8`/`0x200011E0`. "Send" = set the send-state word
to `0xFFFF` (one-shot; shadow then resets to its default). `S = 0x2000167A`. A `0x6F` is handled only
when all seven send-state words are `< 0x32`, else it stays pending; every id (no-ops included) ends by
copying 8 bytes `0x200017A6 → 0x200012E0`.

### A.1 UART `0x6F` settings — platform 5 (`tbb`@0x0800C8AC, target = 0x0800C8B0 + 2·b)

Table bytes: `47 39 6a 84 85 86 87 a5 b6 f0 ef ee ed ec eb ea e9 e8 e7 e6 e5 e4 e3 e2 e1 e0 df` (+pad 00).
`p1` = setting value.

| id | action |
|---|---|
| 00 | no-op |
| 01 | if p1≤7: `5BD[2] = table@0x0800E7B8[p1]`; send |
| 02 | if p1≤0x14: `5BD[1] = (…&7) \| p1<<3`; send |
| 03–06 | `5BD[0]` bits1:0 = 01 if p1 else 10; send (03–05 fall through to 06) |
| 07 | `S[0x12E]` bits7:5 = p1&7; `5BD` & `5C0` states = `0xE000` (starts profile sequences) |
| 08 | if p1≤3: `5BD[2] = (…&0x1F) \| {0:20,1:A0,2:60,3:40}`; send |
| 09 | if p1≤2: `S[0x12E]` bits2:0 = p1; `5C0[0]=00`, `5C0[1]={0:20,1:10,2:00}`, state `0xF010`; then a 2nd frame `[0..1]={40 20,20 10,00 20}` |
| 0A–11 | no-op (separate branches) |
| 12 | `5FB[4]` bits3:2 = 01 if p1 else 11; send |
| 13, 14 | no-op |
| 15 | clear `5FB[2].0` & `5FB[3].7`; p1→`[3]\|=80` else `[2]\|=01`; send |
| 16 | `5BD[7]` bits7:6 = 01 if p1 else 10; send |
| 17, 18 | no-op |
| 19 | p1≠0: `3C7[5]` bits7:6=10 state `0x5C00`, scheduler puts bits7:6 back to 01; p1=0 no-op |
| 1A | box-local: `S[0x134].7 = param[7] = (p1≠0)` |

Ids beyond 0x1A (already recovered by Ghidra): 1C–27 `tbb`@0x0800C8DA (12 B); 29–2E `tbh`@0x0800C8F8
(6 halfwords); 1B/28/30–33/40/81 by compare chain. **Keep the no-ops and separate branches** for byte
identity.

### A.2 CAN `0x63D` d0 — platform 6 (`tbb`@0x08008F24, target = 0x08008F28 + 2·b)

Table bytes: `0e 2c 4a 68 7f 9d cd db e9` (+pad 00). A 2nd `tbb`@0x08008F38 handles `0x81..0x88`
(already recovered). "Panel" = `S[88]=code, S[89]=1, 0x20001271=1, timeout 0x20001270=0x14`, emitted in
UART `0x21`. "Key" = immediate UART `0x11` with that key code.

| d0 | action | d0 \| 0x80 |
|---|---|---|
| 0 | panel 0x2B | panel 0x2B |
| 1 | panel 0x06 | panel 0x06 |
| 2 | panel 0x62 | panel 0x62 |
| 3 | toggle `S[0].4` (forced camera) | same |
| 4 | panel 0x63 | panel 0x63 |
| 5 | **panel 0x39** | **panel 0x31** |
| 6 | **key 0x07** | **key 0x03** |
| 7 | key 0x11 | key 0x11 |
| 8 | key 0x04 | key 0x04 |
| other | only `0x20001271 = 0` | |

### A.3 Fixed data tables (frames are 8 bytes, sent in order)

**5FB sequences (5 frames each):** `0x0800E6EC` (state C100, id 31), `0x0800E714` (C200, id 32),
`0x0800E73C` (C300, id 33) — see the agent dump; e.g. E6EC = `00·8` / `00 00 06 00 00 00 00 00` /
`00 03 06 03 1f 03 00 00` / `00 03 00 03 1f 03 00 00` / `00·8`.

**5BD profile sequences** (profile = `S[0x12E]>>5`; bytes 4–7 always 00; shadow resets to
`00 f0 00 f0 00 00 00 00`):
- `0x0800E7C0` profile 4 (8): `41 10 00 00`,`55 10 00 f0`,`55 10 61 00`,`55 10 60 00`,`55 10 00 00`,`45 10 00 00`,`41 10 00 00`,`01 10 00 00`
- `0x0800E800` profile 0 (7): `55 10 00 00`,`55 10 24 00`,`55 10 20 00`,`55 10 00 00`,`45 10 00 00`,`41 10 00 00`,`01 10 00 00`
- `0x0800E838` profile 3 (7): `10 f0 00 f0`,`55 10 03 00`,`55 10 40 00`,`55 10 00 00`,`45 10 00 00`,`41 10 00 00`,`01 10 00 00`

**5C0 profile sequences (2 frames; 2nd becomes the live shadow):**
- `0x0800E870` p4: `40 24 e8 fc 00 14 e0 00` / `00 00 e0 fc 00 14 e0 00`
- `0x0800E880` p0: `00 00 e0 fc 00 10 e0 00` / `40 24 e8 fc 00 10 e0 00`
- `0x0800E890` p3: `40 24 e8 fc 00 04 e0 00` / `20 18 f0 fc 00 04 e0 00`

**Language map `0x0800E764`** — 42 LE u16, index = `0x9A` p1 (0..0x29), low byte → `5BD[5]`:
`12,12,5,20,26,18,43,42,10,34,27,31,17,9,21,2,45,12,37,12,36,12,46,33,12,8,24,12,38,35,47,7,3,16,12,22,23,32,29,30,40,41`

**`0x0800E7B8`** (ids 01/81): `03 04 02 05 01 06 07 08`.

**UART TX table `0x0800E608`** — 12 × {cmd,len,0,0,u32 data,u32 shadow}:
`11`/0A→`S`(167A)/17B2, `12`/0A→1687/17BF, `31`/0C→16BD/17F5, `41`/0C→16CA/1802, `21`/02→1702/183A,
`E8`/07→16E6/181E, `13`/0A→1693/17CB, `14`/0E→169D/17D5, `18`/0A→16AB/17E3, `F0`/11→16EE/1826,
`61`/0C→17A6/18DE, `26`/02→16FF/1837. Plus a separate `0x0800E6E0` entry `1A`/0C→`T`(25CC)/25FC.

**UART RX table `0x0800E698`** — 6 × same layout (both pointers equal; received-flag at dst+len):
`24`/02→18EA, `9A`/02→18FE, `F2`/02→18F2, `1B`/04→18ED, `6A`/03→18F5, `6F`/04→18F9.

**Startup scatter `0x0800E8A0`** {src,dst,size,fn}: `{E8D0,20001000,0x28C, RLE@0x0800243C}`,
`{0x0800101C,20000000,0x600, zero@0x08002478}` (**unused source, but the odd value must be reproduced**),
`{E8DC,2000128C,0x1D9C, zero}`. RLE `.data`@0x0800E8D0 = `01 de 04 ff 90 d0 03 01 af` → 0x28C zeros
except `0x200010DC = 64,000,000`. `0x0800E8D9..E8FF` zero padding to image end.

Misc constants the rebuild must emit: `0x0800E59C/E5AC/E5BC/E5DC` RCC prescaler tables; `0x0800E5F8`
airflow-mode map `00 03 06 05 0b 0c 0d 0e` (all 3 dispatchers); `0x0800E600` `ff·8` (all-radar-empty
compare); the version string `"H1N4LNF30A-230427"` at `0x0800B920`.

### A.4 Live code with NO Ghidra function (must be in the image)

- **Preamble `0x0800202A..0x08002209`**: 60 × 8-byte stubs (`push{r4,lr}; bl X; pop{r4,pc}`). First 59 are
  IRQ/fault trampolines the bootloader vector table points straight at — **addresses fixed**; real
  handlers at 0x08002112 can_rx, 0x0800212A exti9_5, 0x08002152 tim2, 0x0800215A tim3, 0x080021A2 usart2,
  0x080021B2 exti15_10; IRQ 53/55/56 → bare `bx lr`; the rest load a fatal code (0x65..0xA4). Stub #60
  `0x08002202` is the app entry (bootloader `bl` here) → calls 0x08002400. Startup RLE/zero-fill at
  ~0x0800229C–0x08002493. → **crt0.S regenerates this exactly from the image** (`gen_crt0.py`).
- **Dead but present (no caller found anywhere):** 0x08007546 CAN TX2-ring drain, 0x080076C4 CAN TX2-ring
  enqueue, 0x0800A0A2 radar-zone converter (+ its own `tbb`@0x0800A0AE `11 10 0d 0c 09 08 05 04`, differs
  from Jeep), 0x0800AFD8 key-repeat sender, 0x0800B150 `memset`, 0x0800B192 bitfield-extract,
  0x0800B1B4/B26A/B36C/B3F4/B44E ASCII parsers. **0x0800B150 and 0x0800B192–B477 are byte-identical to the
  Jeep image** (at 0x080085B0 / 0x080085F2–88D7); the two ring functions match too. → reuse Jeep source,
  **no dead-code elimination** on those units.
- **~7 KB unused HAL library** scattered in the gaps across 0x08002000–0x08007440 → comes with the Jeep
  HAL when linked without `--gc-sections` on those objects.
- Tiny unreachable fragments to still emit: 0x08002E2E (after `wwdg_force_reset`), a dead branch at
  0x080084E6 in `DispatchCanPlatform3`.

---

## Appendix B. Rebuild corrections (verified against the stock machine code)

Found while reconstructing + emulating the firmware (`test/emu/`); these supersede the static reads where
they differ. Emulation compared each rebuilt function to the stock code on identical RAM/inputs.

**UART (§5 / Appendix A):**
- `0xF2` needs `p0 == 0x10` (16), not decimal 10.
- `0xE0` (IAP entry): stock matches the **command byte only** — any valid `E0` frame resets the box; it is
  not a full-frame compare against `cfg::kIapResetFrame`.
- `0x1B`: platforms 3 and 6 also require `p2 != 0`; platform 5 does not.
- Settings `0x20/0x21/0x24`: a value > 2 still clears the field and sends.
- Setting `0x09` second frame for value 2 is `00 20`; the shadow keeps those bytes and is saved to `param[0x10]`.
- `0xFC` loopback replies (`p2 = FA`): stock does **not** rewrite the `5A A5` preamble — it reuses what the
  previous frame left in the buffer.
- `kVersionBuf` is `0x200016EE` (`S+0x74`), not `0x200016E0`. `kUartMaxPayload`: stock accepts `LEN` up to
  **0x91** (the `0x37` in `app_config.hpp` is a Jeep value).
- UART link block is one contiguous run `0x200013AC–0x20001678`; RX frame at `0x200015D7`, ACK queue at
  `0x2000166D`.

**CAN (§6 / Appendix A):**
- A.2 confirmed, both asymmetric pairs (`5/85`, `6/86`).
- `0x63E` (knob) uses its own pending flag `0x20001272`, not the `0x63D` flag `0x20001271`.
- `0x0C2`: the steering low byte is 0 only when **not** clamped; when clamped it is `0x18` (from `0x1518`).
- Radar converter `0x0800A0A2` takes codes 2..9 in pairs: `2/3→zone 1, 4/5→2, 6/7→3, 8/9→4`, else `0xFF`.
- **The TX2 ring has ONE entry, not 100.** Tail fixed at 0, so enqueue always reports full; its transmit
  hook `0x08002C0A` (`util_shl32` in Ghidra) is a stub returning 0 (the ring is effectively dead).
- `S[0x3A]`: bit0 = a CAN frame was received; bit2 = TX is getting through (cleared after the pump is
  blocked ~100 times).
- `0x314`, `0x407` set no "seen" flag. `0x450` (P3) and `0x0AA` (P5) are matched but ignored.
- Factory frames: `0x7FC` is handled only on P3; `0x7FF` on P3 and P6, not P5.
- The "~500 tick" post-ACC TX hold-off is 500 passes of 8 ms and only runs in bus state 2; ACC-off leaves
  state 2 on the same pass, so it likely never runs down in practice.

**Core (§4):**
- Keypad scan-timer check is effectively `(timer == 0) | 1`, so the matrix scans on **every** pass.
- Buzzer sounds only with ACC on, and either in reverse or (sound setting on + front radar seen). "Front
  radar seen" = `0xEA` at `0x20000F01`, which start-up never zeroes (it lives in the `0x20000600..0x20001000`
  gap the stock scatter skips).
- Parking-brake status line is forced low when `S[0x10]` bits 0 and 5 are both set.
- ACC latch also drops on `S[0x0F]` bits 7/6 or `S[0]` bit 6 — not only the ~61-minute idle timeout.
- A.4 dead helpers match the Jeep **image** but there is no Jeep **source** for them; they were written from
  the disassembly. `0x08002000..0x08002029` is marked "unreachable filler" but holds live `__rt_entry`
  (armcc C-library) code in stock — harmless to diverge, since our GCC start-up does not use `__rt_entry`.
