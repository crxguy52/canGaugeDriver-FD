# canGaugeDriver-FD

Arduino firmware for an engine-swapped NB Miata. It reads HS-GMLAN from a GM ECM and drives the stock instrument cluster.

It was developed on an LFX V6 with an E92 ECM. It runs on a [CANBed FD](https://www.seeedstudio.com/CANBed-FD-Arduino-CAN-FD-Development-Kit-p-4724.html) (ATmega32U4 + MCP2517FD), paired with the [baseboard](https://github.com/crxguy52/canGagueDriver-baseBoard), which level-shifts the cluster and car signals between 12 V and 5 V.

```
 GM ECM ──HS-GMLAN 500k──► CANBed FD ──5 V──► baseboard ──12 V──► NB cluster
                              ▲   │
   fuel sender, bus voltage,  │   └──► 0x780 status frame back onto the bus
   CEL and A/C inputs ────────┘         (for a dash logger, e.g. pyCANdash)
```

## What it does

| Cluster item | Source | How it's driven |
|---|---|---|
| Tach | Engine RPM (CAN) | Variable-frequency square wave |
| Speedo | Vehicle speed (CAN) | Variable-frequency square wave |
| Coolant gauge | Coolant temp (CAN) | PWM, calibrated to the gauge's C / center / H marks |
| Fuel gauge | Fuel sender (ADC) | PWM, calibrated to E / ½ / F |
| Oil pressure gauge | Oil pressure (CAN) | On/off against an RPM-dependent threshold |
| Check engine light | ECM MIL output (digital in) | On/off |
| Battery light | Bus voltage (ADC) | On below a threshold |
| Shift light (ABS lamp) | Engine RPM (CAN) | On above the shift RPM |
| Warning blinker (SRS lamp) | Any of: low oil pressure, hot coolant, low voltage (engine running) | Blinks |

It also transmits `gaugedriver_status` (0x780, 10 Hz): bus voltage, fuel level, the A/C request switch and the CEL input. The layout is in [`dbc/gaugeDriver.dbc`](dbc/gaugeDriver.dbc).

The ECM can also be made to run the A/C compressor, by sending the Platform/BCM frames 0x1F1 and 0x4E9. This is implemented but compiled out. Uncomment `AC_COMPRESSOR_ENABLE` in [`src/hwdefs.h`](src/hwdefs.h) once the A/C wiring is connected.

### CAN messages received

| ID | Message | Signals used | Rate |
|---|---|---|---|
| 0x0C9 | Engine General Status 1 | engine RPM | 80 Hz |
| 0x3E9 | Vehicle Speed and Distance | vehicle speed | 10 Hz |
| 0x4C1 | Engine General Status 4 | coolant temp | 2 Hz |
| 0x4D1 | Engine General Status 5 | oil pressure | 2 Hz |

## Pinout (CANBed FD)

| Pin | Function | | Pin | Function |
|---|---|---|---|---|
| D0 | A/C request in | | D9 | Fuel gauge PWM |
| D1 | CEL in | | D10 | Oil pressure gauge |
| D2 | SRS lamp (warning blinker) | | D11 | Tach |
| D3 | Speedo | | D12 | Battery lamp |
| D4 | CEL lamp | | D13 | Status LED (high during each main-loop tick) |
| D5 | Coolant gauge PWM | | A0 | Bus voltage |
| D6 | ABS lamp (shift light) | | A1 | Fuel sender |
| D7 | MCP2517FD INT (unused) | | D17 | MCP2517FD chip select |

Pins are defined in [`src/hwdefs.h`](src/hwdefs.h). The ISRs write the tach, speedo and SRS port bits directly, so if you move those pins, update [`src/interrupts.cpp`](src/interrupts.cpp) too.

## Building and flashing

Use the Arduino IDE, or arduino-cli with the Leonardo board:

```
arduino-cli compile --fqbn arduino:avr:leonardo .
arduino-cli upload  --fqbn arduino:avr:leonardo -p <PORT> .
```

The CAN library ([Longan_CANFD](https://github.com/Longan-Labs/Longan_CANFD)) is vendored in `src/Longan_CANFD` with a few local fixes. Don't install a separate copy, or the two will conflict.

## Configuration

| File | What's in it |
|---|---|
| [`src/hwdefs.h`](src/hwdefs.h) | Pins, CAN IDs, scaling factors, fuel-sender lookup table, A/C enable |
| [`src/limits.h`](src/limits.h) | Gauge PWM calibration, oil / voltage / coolant warning thresholds, shift RPM |
| [`src/timers.h`](src/timers.h) | Main loop rate, timer prescalers, CAN RX frames per tick |

To get serial output (decoded values, warning flags, RX FIFO overflow count), uncomment `#define DEBUG` at the top of [`canGaugeDriver-FD.ino`](canGaugeDriver-FD.ino).

## Bench testing

The Python tools in [`test_scripts/`](test_scripts) run under [PDM](https://pdm-project.org). Run `pdm install` first. They need Linux with a SocketCAN adapter on `can0`.

- **`replay_logfile.py`** replays a recorded drive (`GMLAN_*.blf`) onto the bus, so the cluster can be tested without the car. Run it from the repo root:
  ```
  pdm run python test_scripts/replay_logfile.py
  ```
- **`ac_compressor_cycle.py`** is a prototype of the A/C compressor request. `--debug` runs it without hardware.
- **`dutyTest/` and `freqTest/`** are small sketches used to calibrate the gauge PWM and frequency outputs.

## How it works

- **Main tick.** Timer0 runs a 250 Hz tick. Each tick reads up to a few frames from the MCP2517FD's 16-deep RX FIFO, then sets the outputs. At 10 Hz it also reads the ADCs and sends the status frame.
- **CAN filtering.** The MCP2517FD filters in hardware, so only the four IDs above reach the FIFO.
- **Tach and speedo.** Timer1 runs free. Its compare channels generate the tach and speedo frequencies, and a third channel blinks the warning lamp.
- **Coolant and fuel PWM.** Timer3 provides the coolant PWM through `analogWrite`. Timer4 interrupts generate the fuel PWM in software, because Timer1 owns that pin's hardware PWM.
- **No `millis()` or `delay()`.** Timer0 is reconfigured for the tick, so neither works after `setup()`. Work is scheduled by counting ticks instead.

[`CLAUDE.md`](CLAUDE.md) has more detail on the architecture and the timing constraints.

## History

This is the port of [canGaugeDriver](https://github.com/crxguy52/canGaugeDriver) from the original CANBed (MCP2515) to the CANBed FD. The MCP2515 has only two RX buffers, and it dropped oil-pressure frames that the ECM sends back to back. The MCP2517FD's RX FIFO fixes that.

## License

MIT. See [LICENSE](LICENSE).
