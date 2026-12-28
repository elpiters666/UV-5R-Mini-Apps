# APRS — receive, background mode and bench verification

This page documents APRS 1.24: the receive path changes, the HackRF bench
tests, the background `MODULATION = APRS` mode, the dual-watch (A/B)
feasibility analysis, the task-bar notification behaviour and the Android
background GPS configuration.

> Test callsigns in this document (`N0CALL-1`, `N0CALL-2`, `N0CALL-3`, `N0CALL-1`)
> are invented for bench testing. Test coordinates, device addresses and raw
> captures are not committed to the repository.

## Receive path (APRS 1.12 → 1.24)

The app uses the BK4819 FSK modem as a 2400 samples/s sampler (two samples per
1200 baud bit), the same approach as TNC BLE / RNS TNC:

- `REG_72 = 24778` (2400 Hz sample clock), `REG_5D |= 0x00E0` (long capture
  window), sync word `0xFFFC` (the flags as they look at 2 samples/bit).
- Both sample streams are decoded in the app (NRZI, flags, bit stuffing, FCS).
  APRS 1.24 allocates only two `Dx_t` streams in scratch RAM (676 bytes).
- The FSK FIFO is polled as RNS TNC does; redraws are deferred while the
  carrier is on or while flags were seen in the last 1.5 s, so the FIFO does
  not overflow during a frame.
- After a valid frame is decoded the receiver is re-armed immediately
  (`rx_rearm`) instead of waiting for the 5 s capture window to expire, so
  messages and acknowledgements can follow one another.
- The long window is restarted only in a quiet moment, matching RNS TNC.
- Bandwidth/modulation are forced and checked only when the app starts
  (APRS 1.18): `narrow = false`, `wfm = false`, modulation FM, `RADIO_Apply()`
  and verification of `REG_43 == 0x3028` (WIDE FM filter), with a fallback
  write if the radio changed it. There is no periodic re-check while running.

The background mode uses the same receiver code in `vm_tick()` (no screen
drawing). It does not write flash: settings are read once at start, GPS fixes
stay in RAM, and saves happen only on the foreground settings path.

## HackRF bench tests

The PortaPack was switched from Mayhem to HackRF mode with the Mayhem shell
command `hackrf` (USB PID becomes HackRF One `1d50:6089`). The bench script is
[`bench/aprs_hackrf.py`](bench/aprs_hackrf.py) (Bell 202 AFSK, AX.25 UI frame
builder, CRC-16/X.25, bit stuffing, NRZI, FM IQ through `hackrf_transfer`, and
an FM demodulator + AFSK/HDLC decoder for receive).

Verified in the tests:

| Test | Result |
|---|---|
| HackRF TX → radio foreground | Status (`>...`), position (`!DDMM.mmN/DDDMM.mmW-` style) and message frames received; list showed `N0CALL-1`, `N0CALL-2`, POS distances and message view. |
| HackRF TX message → radio → radio auto-ACK → HackRF RX | Message received (`HELLO BENCH`); ACK decoded: `N0CALL-1>APZUV5,WIDE1-1,WIDE2-1::N0CALL-1   :ack1`. |
| Radio sent message → HackRF RX → HackRF ACK → radio | Radio transmitted `...:TEST{01`; HackRF decoded it and sent `:N0CALL-1 :ack01`; radio showed `IT WAS RECEIVED` / `MESSAGE RECEIVED`. |
| APRS 1.24 background mode | Main screen in VFO at 144.390 with `APRS W L`; message from `N0CALL-2` showed note `MSG FROM N0CALL-2` and the radio's auto-ACK was decoded by HackRF; status from `N0CALL-3` showed `N0CALL-3 STATUS` on the main screen bottom line. |

Bench parameters that worked: 144.390 MHz, 2.4 MS/s HackRF sample rate, TX
deviation about 8 kHz (5 kHz also worked) and TX gain about 10–15 dB. A
deviation of 2 kHz was not decoded by the radio. The radio receiver window
stays busy for a few seconds after a sync; the re-arm change removes that wait
after successfully decoded frames.

## Background mode (`MODULATION = APRS`)

The APRS app is also a main-screen mode (`#define APP_MODE 1`). It is defined
by selecting **APRS** in `MODULATION` on a side; when the main screen is
active the app starts in the background on that side's **VFO frequency**.
There is no separate frequency stored for the mode: change the side's VFO (or
the APRS app's `FREQ`/`REGION` before leaving it) to choose the channel.

- Call sign, SSID, latitude, longitude, icon and beacon period come from the
  radio's APRS configuration (`APRSCONF`, the same 10 bytes the APRS app edits).
- `BLE`, `FORMAT` and `SAVE POS` come from the app's own store record loaded at
  start.
- The app sets WIDE FM/FM at start, arms the receiver, and `leave()` calls
  `APP_Background(vm_tick)`. It stays resident while the main screen is shown.
- The mode stops when another app opens, the side/mode/frequency changes, a
  scan or transmission needs the receiver, or dual watch starts; it is started
  again after at most 3 s when conditions allow.
- Received messages call `APP_Notify()`: screen wake, green LED blink and the
  envelope icon in the top bar until the app is opened; the main-screen bottom
  line shows `MSG FROM <call>` for 8 s. Status/positions use `APP_ModeSay()` on
  the bottom line (`<call> <KIND>`/distance).
- Verified on radio with APRS 1.24 (see table above). A debug build with
  `DEBUGGING=1` must not be used for background tests: the diagnostic monitor's
  `SCRATCH_Get()` call ends the background app on the first sync. Release build
  1.24 has no forced `DEBUGGING`.

## Two channels A/B and time slicing — feasibility

Not supported by the current Open-UV5R-Mini core, and not implementable from
the apps repository alone:

- `mode_tick()` runs only the active side's `s_mode[s_active]`; a mode on the
  other side is never started.
- `s_dw_runs` / `dw_tick()` explicitly stop dual watch while a mode is active
  (`s_mode[s_active]` is in the busy condition), and `mode_tick()` requires
  `!s_dw_runs`. While dual watch peeks at the other side, `gVfo` is swapped and
  `APP_Vfo()` returns the active side's VFO; a mode is stopped on frequency
  change (`s_mode_freq`).
- The app API has no way to listen to the other side's VFO or to be notified
  of a side retune, and only one background app slot exists.

A core firmware change in Open-UV5R-Mini would be required: allow dual watch
time-slicing while a mode is resident, pause/resume the mode around side
retunes (re-arm FSK after each retune), expose the side/frequency change to
the app, and keep its scratch RAM reserved. That is outside this apps repo and
is documented here as a design prerequisite rather than implemented.

## Task-bar icons and pending APRS items

The core provides one notification icon: `UI_F_NEWS`, the envelope drawn in
the top bar by `APP_Notify()` while `s_news` points at the background app.
APRS 1.24 uses it for received messages; opening the app clears it.

The APRS app parses `POS`, `STATUS`, `OBJECT`, `ITEM`, `WX`, `TELEM`, `3RD PT`,
`MSG`/`MSG ME`, `ACK`, `REJ`, `MIC-E` and `OTHER`. In background, only
messages-to-me (`MSG ME`) raise the envelope and LED; other kinds update the
8 s bottom-line note. Distinct alert/object/weather icons, counts or
priorities need a core API extension (`ui/status.h` icon enum and `APP_Notify`
kind/count arguments), which is not in this apps-only change.

## Android background configuration

See [android/README.md](android/README.md) and the sanitized MacroDroid export
[android/APRS_GPS_BLE.macro](android/APRS_GPS_BLE.macro). The working stack is
MacroDroid + BLE Tasker Plugin (`nl.steinov.bletaskerplugin`), with the radio
APRS app's `BLE` option **ON**; no Shizuku is needed. The macro sends the
current phone fix as `$GPS,lat,lon` over the Nordic UART Service every five
minutes, even with the phone locked in the background. The exported macro has
the radio's BLE address replaced by `AA:BB:CC:DD:EE:FF`; replace it after
import. No coordinates, device addresses or personal data are included.
