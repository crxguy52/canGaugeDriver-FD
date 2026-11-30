# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Arduino firmware that reads HS-GMLAN (500 kbps) from a GM ECU (LFX V6, E92 ECM) and drives the stock NB Miata cluster: tach, speedo, coolant gauge, and warning lights. It will also command the ECM's AC compressor by impersonating the BCM/Platform (implemented in firmware but compiled out until `AC_COMPRESSOR_ENABLE` in `src/hwdefs.h` is uncommented; prototyped in Python). Used with a separate [baseboard](https://github.com/crxguy52/canGagueDriver-baseBoard) that level-shifts 12 V ↔ 5 V.

**Target hardware:** the Longan **CANBed FD**: an ATmega32U4 with an MCP2517FD CAN controller, run in Normal CAN 2.0 mode (HS-GMLAN is classic CAN). This repo is the port from the original MCP2515 CANBed (`canGaugeDriver`); the timer, ISR, and pin code are unchanged.

The code is AVR-specific: it writes Timer0/Timer1 registers and `OCR1C` directly.

## Build / flash

There is no build script. Use the Arduino IDE or arduino-cli with a Leonardo-compatible FQBN:

```
arduino-cli compile --fqbn arduino:avr:leonardo .
arduino-cli upload  --fqbn arduino:avr:leonardo -p <PORT> .
```

The sketch is `canGaugeDriver-FD.ino`. Everything under `src/` is compiled recursively, including the vendored `src/Longan_CANFD` library (sources in `src/Longan_CANFD/src/`). Don't install a separate Longan_CANFD library: it would conflict with the vendored one.

The vendored library has **local patches**, each marked `LOCAL PATCH (canGaugeDriver)`. Re-apply them if the library is ever updated:
- `begin()` sets `__flgFDF` from the raw speed argument. Upstream set it for every speed, so every TX object had FDF/BRS set; only CAN 2.0 mode masked this. BRS now follows `__flgFDF`.
- `readMsgBufID(status, ...)` returns `CAN_NOMSG` on an empty FIFO. Upstream returned `CAN_OK` and read a stale object.
- In CAN 2.0 mode the read takes 8 data bytes over SPI, not 64, and clamps `len` to 8, so the caller's buffer can be `CAN20_MAX_DATA_BYTES`.
- `checkClearRxOverflow()` is new. It reads and clears RXOVIF of the RX FIFO.
- A send checks the TX FIFO once and drops the frame if it's full. Upstream polled up to 50 times, about a ms per send when nothing ACKs (bench with no ECM).
- The RX FIFO depth is the macro `MCP2518FD_RX_FIFO_DEPTH`.

Other library facts: `begin()` always returns `CAN_OK` (`can_init()` checks the operating mode instead). The default clock is 20 MHz, matching Longan's CANBed FD examples. The RX FIFO is 16 frames and the TX FIFO 8.

There are no unit tests for the firmware.

## Python bench tools (`test_scripts/`)

Managed with PDM (`pdm install`, then `pdm run python <script>`). Both scripts use the `socketcan` interface on `can0`, so they need Linux with a SocketCAN adapter.

- `replay_logfile.py`: replays the recorded `GMLAN_*.blf` onto the bus so the firmware can be bench-tested without the car. Run it from the repo root, because the log path is relative.
- `ac_compressor_cycle.py`: prototype of the Platform→ECM AC request (frames 0x1F1 at 100 ms and 0x4E9 at 1 s, ECM replies in 0x3D1). It supports `--debug`, which runs without hardware. It imports `cantools`, which is **not** in `pyproject.toml`, and loads a DBC from `../../../dbc/gmlan_v1.7_custom.dbc`, which is outside this repo.

## Firmware architecture

Control flow:

```
Timer0 COMPA ISR (MAIN_INT_FREQ_HZ) ──sets──> flag_mainloop
loop(): on flag_mainloop
  ├─ service_can_rx(CAN_RX_MAX_FRAMES_PER_TICK) → handle_received_message()  (src/can.cpp)
  │     read frames from the MCP2517FD RX FIFO until empty or the cap, decode into EngineData
  ├─ every COUNT_INTVL_V_BUS ticks: read ADCs (vbus, fuel), CEL in, AC req;
  │     send_gaugedriver_status() on ID_GAUGEDRIVER (0x780, layout in
  │     dbc/gaugeDriver.dbc, copied into pyCANdash's gmlan_v1.10_custom.dbc)
  ├─ if AC_COMPRESSOR_ENABLE: TX 0x1F1 Platform Gen Status (FREQ_V_BUS_HZ,
  │     offset half a slot) and 0x4E9 Platform Cfg Data (1 Hz)
  └─ set_outputs() (src/outputs.cpp): lights, coolant/fuel PWM, tach/speedo
        intervals, warn_blink_flag = any(flag_oil_low, flag_cool_hot, flag_v_low)

Timer1 (free-running 16-bit, normal mode), three compare channels:
  COMPA → toggle tach pin,  OCR1A += count_intvl_tach
  COMPB → toggle speedo pin, OCR1B += count_intvl_speed
  COMPC → toggle SRS pin as warning blinker

Timer3 (Arduino default)  → analogWrite on the coolant pin (OC3A)
Timer4 (fast PWM, ~488 Hz, no OC pins connected) → fuel gauge
  OVF   → fuel pin high
  COMPA → fuel pin low,  OCR4A = fuel_duty
```

Key points that span files:

- **Timer0 is taken over** (`timer0_init`), so Arduino `millis()`, `delay()`, and `micros()` are wrong or broken after `setup()` calls it. Schedule work with `loopCount` and the `COUNT_INTVL_*` constants instead.
- **Gauge frequency output** works by adding a half-period to the compare register on each ISR (`OCR1x += interval`). `set_outputs()` computes the interval (`TIMER1_FREQ/(2*rpm*RPM2HZ)`).
- **Gauge duty-cycle output.** Timer1 owns OC1A/OC1B, so `analogWrite` is broken on the fuel (D9) and oil (D10) pins. Fuel uses Timer4 interrupts instead. Timer4's own outputs can't be used, because D9 (#OC4B) and D10 (OC4B) share `OCR4B`. Coolant (D5) is on Timer3, so `analogWrite` still works there. Oil is on/off via `digitalWrite`. Calibration values are in `src/limits.h`, measured with `test_scripts/dutyTest`.
- **ISRs write the ports directly** (`PORTB`/`PORTD`) for speed. The bit used in each ISR must match the pin in `hwdefs.h`.
- **Globals shared with ISRs** are defined in the `.ino` and `extern`-declared in `src/interrupts.h`. The ISRs don't touch `engData` (not `volatile`); `set_outputs()` copies what they need into the `volatile` globals, writing 16-bit ones inside `ATOMIC_BLOCK`.
- **CAN RX filtering** is done in hardware by the MCP2517FD filters set in `can_init()` (`src/can.cpp`). There is one exact-match filter per ID, all feeding one 16-deep RX FIFO (`MCP2518FD_RX_FIFO_DEPTH`). To add an RX message, add a filter there *and* a `case` in `handle_received_message()`. (On the old MCP2515 board, two RX buffers dropped 93% of oil-pressure frames, because `ENGINE_GENERAL_STATUS_4`/`_5` arrive a fraction of a ms apart. The FIFO removes that problem.)
- **CAN RX is read once per 250 Hz tick**, at most `CAN_RX_MAX_FRAMES_PER_TICK` frames, so the tick body stays short. Leftovers wait in the FIFO. The cap times the tick rate must stay well above the filtered frame rate (about 94 frames/s now). In `DEBUG` the serial print reports `rx ovr`, the number of print periods in which the FIFO overflowed. With `CPU_LED_MAINLOOP` the LED is high for the tick body. The INT pin (D7) is configured but unused.
- **The timing constants form a chain.** In `src/timers.h`, the preprocessor picks the Timer0 prescaler from `MAIN_INT_FREQ_HZ` and `F_CPU`, and every `COUNT_INTVL_*` value is derived from `MAIN_INT_FREQ_HZ`. Change frequencies there, not in the derived values.

Where configuration lives:

| File | Contents |
|---|---|
| `src/hwdefs.h` / `hwdefs.cpp` | pins, CAN IDs, scaling factors, fuel-sender lookup table (ADC counts → gallons, used with `interp1f`) |
| `src/limits.h` | coolant gauge PWM breakpoints, oil-pressure / bus-voltage / shift-light thresholds, min RPM/MPH for output |
| `src/timers.h` | loop and timer frequencies, prescalers |
| `src/typedefs.h` | `EngineData`, the single shared state struct |

The CAN signal decoding (byte offsets and scaling) in `src/can.cpp` follows GM GMLAN definitions (GMW8762 / GMW8771). Verify any new signal against the DBC or the spec before you add it.
