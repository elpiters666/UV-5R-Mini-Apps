# Soft TNC

Soft TNC 0.93 for Open-UV5R-Mini: a KISS TNC for APRS and packet radio at
1200 Bd over Bluetooth LE or the programming cable. It decodes received audio
in software instead of using the radio's FSK modem.

- Source: [`softtnc.c`](softtnc.c), [`softtnc_ble.c`](softtnc_ble.c),
  [`softtnc_ble.h`](softtnc_ble.h)
- Manifest: [`manifest.json`](manifest.json)
- Icon: [`softtnc.png`](softtnc.png)

## Keys

- `UP/DOWN`: APRS, VFO or typed frequency (six digits = kHz)
- `V/M`: Bluetooth on/off
- `0`: allow phone transmission (`BT TX ALLOWED`; otherwise `BT TX: PRESS 0`)
- `MENU`: filters / + fix
- `EXIT`: leave the app

The app holds its receiver listening with the squelch open while open. This is
why the green RX LED stays on; it goes off when leaving Soft TNC.

## Fork status

Our fork imported upstream Soft TNC 0.93 (`e2012dd`) and added CPU
optimizations in `c611db8` (cached demodulator energies, fewer 64-bit
divisions/lookups, single DAC divmod). The optimized app built to 17444 B vs
17496 B baseline.

## Reticulum integration tests

Full test results, artifacts, problems and pending work for the phone Columba
+ BLE helper + Soft TNC + HackRF/PC Reticulum bench are in
[`RETICULUM_INTEGRATION.md`](RETICULUM_INTEGRATION.md). Earlier optimization
and two-node bench evidence is in
[`../odd/tasks/softtnc-cpu-perf.md`](../odd/tasks/softtnc-cpu-perf.md).
