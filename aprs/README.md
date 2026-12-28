# APRS — receive, background mode, APRS conformance and bench verification

This page documents APRS 1.28: the receive path changes, the HackRF bench
tests, the background `MODULATION = APRS` mode, APRS format conformance, message
retries, reply-ACK message numbers, alert/emergency, pending messages, BLE quiet gating, symbol names, the
dual-watch (A/B) feasibility analysis, the task-bar notification behaviour and
the Android background GPS configuration.

> Callsigns in this document (`N0CALL-1`, `N0CALL-2`, `N0CALL-3`, `N0CALL-4`,
> `N0CALL-5`) are generic placeholders; no real station is identified. Test coordinates, device addresses and raw
> captures are not committed to the repository.

## Receive path (APRS 1.12 → 1.24)

The app uses the BK4819 FSK modem as a 2400 samples/s sampler (two samples per
1200 baud bit), the same approach as TNC BLE / RNS TNC:

- `REG_72 = 24778` (2400 Hz sample clock), `REG_5D |= 0x00E0` (long capture
  window), sync word `0xFFFC` (the flags as they look at 2 samples/bit).
- Both sample streams are decoded in the app (NRZI, flags, bit stuffing, FCS).
  APRS 1.25 allocates only two `Dx_t` streams in scratch RAM (676 bytes).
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
| HackRF TX → radio foreground | Status (`>...`), position (`!DDMM.mmN/DDDMM.mmW-` style) and message frames received; list showed `N0CALL-2`, `N0CALL-3`, POS distances and message view. |
| HackRF TX message → radio → radio auto-ACK → HackRF RX | Message received (`HELLO BENCH`); ACK decoded: `N0CALL-1>APZUV5,WIDE1-1,WIDE2-1::N0CALL-2   :ack1`. |
| Radio sent message → HackRF RX → HackRF ACK → radio | Radio transmitted `...:TEST{01`; HackRF decoded it and sent `:N0CALL-1 :ack01`; radio showed `IT WAS RECEIVED` / `MESSAGE RECEIVED`. |
| APRS 1.24 background mode | Main screen in VFO at 144.390 with `APRS W L`; message from `N0CALL-3` showed note `MSG FROM N0CALL-3` and the radio's auto-ACK was decoded by HackRF; status from `N0CALL-4` showed `N0CALL-4 STATUS` on the main screen bottom line. |
| APRS 1.25 background mode, BLE ON | Message from `N0CALL-5` was kept across the background-to-app hand-over: the APRS app opened directly on `TEST MESSAGE` with its age; BLE quiet gating left the background receiver working. |
| APRS background + app round trip | HackRF message on 144.390 (60-flag preamble, 8 kHz deviation, gain 15) into background mode: radio showed `MSG FROM N0CALL-2`, auto-ACK `:ack10` was decoded by HackRF, and opening APRS restored the pending message `BG TEST 2`. A radio-composed message `1234{01` (app foreground, 430.930) was captured by HackRF; HackRF returned `:ack01` and the radio changed from `SENT, NO ANSWER YET` to `IT WAS RECEIVED`. |
| APRS 1.28 reply-ACK (firmware 1.0.28) | HackRF sent `:N0CALL-1 :REPLY ACK{AB}07` on 144.390 into background mode; radio replied `N0CALL-1>APZUV5,WIDE1-1,WIDE2-1::N0CALL-2 :ackAB}07` (whole `{AB}07` message number copied into the ACK) and showed `MSG FROM N0CALL-2`. App 1.27 stopped the message number at `}` (so the ACK could not copy the `}AA` suffix); the parser now keeps the full reply-ack `MM}AA` form per APRS 1.2 chapter 14. |

Bench parameters that worked: 144.390 MHz, 2.4 MS/s HackRF sample rate, TX
deviation about 8 kHz (5 kHz also worked) and TX gain about 10–15 dB. A
deviation of 2 kHz was not decoded by the radio. The radio receiver window
stays busy for a few seconds after a sync; the re-arm change removes that wait
after successfully decoded frames. In the APRS 1.25+ background run a 30-flag
preamble was not decoded; 60 flags (500 ms) worked reliably. The round-trip
test used `N0CALL` placeholders; no real callsigns, coordinates, device
addresses or raw captures are kept in the repository.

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
- Verified on radio with APRS 1.24/1.25 (see table above). A debug build with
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
APRS 1.25 uses it for received messages; opening the app clears it.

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


## Pending messages across background and foreground (1.25)

A message received while the app runs as `MODULATION = APRS` used to disappear
when the app was opened: the core clears shared app RAM (`ram_init`) on
`MODULES_Open()` and the storage API refuses writes from a background tick.
The inbox (`Msg_t s_in[2]`) is now also kept in a checksummed record at offset
1024 of the scratch RAM already used by the receive decoder (`PEND_SCRATCH_OFF`,
after the two `Dx_t` streams). The record is written whenever the inbox changes
(new message or read state). When the app opens in the foreground it restores
the inbox from scratch, saves it to the app's own storage (`PEND_KEY`), and
opens the newest unread message directly; a valid storage record is used when
scratch was overwritten by another app. Background mode itself does not write
the external flash (the storage API keeps its rule). If no unread message is
present the normal list is shown. The app keeps the last two messages.

## Position guard (1.25)

`send_beacon()` computes the effective position from the live BLE fix
(`s_gps_ok`) or the static `LAT`/`LON` setting. If neither is set, or the result
is `0,0`, the beacon is refused with `NO POSITION SET`; the radio never
transmits a fake `0000.00N/00000.00W` location. The same guard applies to
automatic and manual beacons.

## APRS format conformance and generated message types

Checked against the APRS Protocol Reference 1.2 (`APRS12c`, the current
compilation linked by How APRS Works; APRS101 is obsolete) and *Understanding
APRS Packets*:

- **Position report / beacon**: `APRS/POSITION` uses `=` (position without
  timestamp, APRS messaging) + `ddmm.hhN` + symbol table + `dddmm.hhW` +
  symbol code + comment `Open-UV5R-Mini` (Chapter 8; fixed 8/9-character
  lat/long, comment <= 43 characters). Destination `APZUV5` is an allowed
  experimental `APZxxx` software identifier (Chapter 4); `WIDE1-1,WIDE2-1` is
  the typical digipeater path. Valid primary symbols `[ > - b k R Y j` are used
  for the eight configured icons.
- **User messages**: `:` + 9-character space-padded addressee + `:` + text
  (up to 40 in the UI, standard 67) + `{NN` (two-digit number). The UI's
  allowed characters exclude `{`, and `AX25_ParseCall` validates the addressee
  (Chapter 14).
- **Acknowledgements**: `:ADDRESSEE:ackNN` copies the received message number
  (1-5 characters) without appending a message identifier; `rej` is recognised
  but not generated (Chapter 14).
- **Reply-ACK `{MM}AA`**: the firmware parser stopped at `}` and lost `AA`, so
  the app would answer `ackMM` instead of the required exact `ackMM}AA`. A
  firmware PR fixes the parser and adds regression checks:
  https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/266 (branch
  `elpiters666:fix/aprs-reply-ack-seq`). Outgoing messages remain the valid
  short `{NN}` format; the app can now ACK incoming `{MM}AA` messages exactly.
- **Not generated by this app**: status (`>`), bulletins/announcements
  (`:BLN...`), objects/items (`;`, `)`), weather (`_`), telemetry (`T`),
  queries (`?`), third-party (`}`) and user-defined (`{`). They are received
  or classified only where the parser supports them.

## Message retries (1.25)

Messages with a message identifier are repeated until ACK/REJ or timeout
(APRS 1.2 Chapter 14). The app uses the de-facto APRS messaging schedule:
immediate send, retry after 30 s, then every 60 s through the first 5 minutes,
then every 5 minutes until about one hour; the status line shows `SENT, NO
ANSWER YET`, `IT WAS RECEIVED`, `IT WAS REFUSED` or `DELIVERY FAILED` (with a
beep on failure). Retries reuse the same message number, wait while the
channel is busy (`RADIO_Carrier`), do not retry after ACK/REJ, and stop if the
user edits the message. The same message number and text are used for each
attempt. Retries run while the APRS app is open in the foreground.

## Alert and emergency (`ALERT`, 1.25/1.26)

APRS has no separate emergency message Data Type; emergency/alert is carried
in a position report: the free-field comment starts with `!EMERGENCY!` or
`!ALERT!` (WB4APR emergency-code convention) and the Emergency symbol is
Alternate Table `\!` (`APRS-Symbols.pdf`); Mic-E equipment also uses the
Mic-E Emergency position comment.

The settings row `ALERT` selects `OFF`, `ALERT` or `EMERGENCY` for automatic
beacons. In addition, on the station list (1.26) the dedicated keys send a
position report immediately with the current location:

- `1` — normal beacon (uses `ALERT` if set)
- `3` — **ALERT beacon**: comment starts with `!ALERT!`
- `4` — **EMERGENCY beacon**: comment starts with `!EMERGENCY!` and symbol is
  `\!` (Alternate Table Emergency)

The position guard applies to all of them (`NO POSITION SET` if no live/static
position). The `ALERT` setting is kept in the app options (`OPT_KEY` bits 3-4);
keys 3/4 are one-shot and do not change the saved setting, so automatic
beacons keep the chosen `ALERT` mode.

**Confirmation (1.27):** every alert/emergency beacon asks before keying:
keys 3 and 4 (also key 1 when `ALERT` is active) open an `APRS ALERT` screen
that states `SENDS LOCATION WITH !ALERT! COMMENT` or `SENDS LOCATION WITH
!EMERGENCY! COMMENT AND EMERGENCY SYMBOL. ONLY FOR REAL DANGER!`, with
`MENU SEND` to confirm and `EXIT CANCEL` to abort. Selecting `ALERT` or
`EMERGENCY` in the settings also asks for the same confirmation before keeping
the change; cancel restores the previous setting. Automatic beacons use the
already-confirmed `ALERT` setting (so background operation works without a
prompt). References: `APRS-Symbols.pdf` (`\!` Emergency) and WB4APR's
emergency/alert comment convention (`!EMERGENCY!`, `!ALERT!`).

## APRS symbol names (1.25)

No bitmap symbols are stored. `APRS_SymbolName()` in `aprs_pkt.c` contains the
two 94-entry APRS symbol name tables from `APRS-Symbols.pdf` (Primary `/` and
Alternate `\`, with overlays `0-9`/`A-Z`/compressed `a-j` mapped per the
specification). The station detail screen shows the documented name in words
(for example `ICON EMERGENCY` or `ICON CAR 3`) instead of raw code characters;
unknown/empty entries fall back to the raw two-character code. The table is
read-only (`const`, about 4.4 KB) with no RAM cost; the APRS module is about
23 KB (6 shelf sectors, well below the 48 KB big slot).

## BLE quiet gating (1.25)

While the APRS app is open or in `MODULATION = APRS`, `gps_poll()` stops the
BLE GPS serial link (`BT_Init(0)`) when the radio is transmitting
(`RADIO_State() == RADIO_TX`), when a carrier is present (`RADIO_Carrier()`),
or while flags were decoded in the last 1.5 s. After the last activity it
keeps the link off for a 3 s guard (`BLE_GUARD_MS`); any new carrier restarts
the guard. Only after continuous quiet does it call `BT_Init(gps_rx_cb)` again.
This avoids BLE advertising/connection bursts during reception and transmitted
audio. The radio's own `BLUETOOTH` setting should stay OFF (as in the Android
setup) so the core monitor does not advertise beside the app; if it is ON the
core monitor can keep the link advertised as documented in
[gps_ble/README.md](gps_ble/README.md). The link is also stopped at the start
and end of every APRS transmission (`tx_frame`).

## APRS data types on the radio (HackRF, fictional PNG station)

Frames were sent from the HackRF/PortaPack (HackRF mode) to the radio APRS app
(foreground, 144.800 MHz, 60-flag preamble, 8 kHz deviation, TX gain 15). All
callsigns are fictional Papua New Guinea (P2) stations `P2DEMO-2` to
`P2DEMO-8`; the position is the fictional PNG location `0630.00S/14530.00E`.
No alert or emergency frame was sent. The screenshots are 3x nearest-neighbour
copies of the 128x128 radio LCD content; the top bar was cropped and the
radio's own callsign and the distance/bearing row were blacked out for
privacy. All callsigns and coordinates shown are placeholders.

| APRS type | Sent information field | Screenshot |
|---|---|---|
| Position (`!`, no timestamp, no messaging) | `!0630.00S/14530.00E>FICTIONAL PNG POS` | [`images/types_position.png`](images/types_position.png) |
| Status (`>`) | `>FICTIONAL PNG STATUS` | [`images/types_status.png`](images/types_status.png) |
| Object (`;`, live, DHM timestamp) | `;PNGDEMO  *092345z0630.00S/14530.00E>FICTIONAL PNG OBJ` | [`images/types_object.png`](images/types_object.png) |
| Item (`)`, live) | `)PNGITEM!0630.00S/14530.00E>FICTIONAL PNG ITEM` | [`images/types_item.png`](images/types_item.png) |
| Positionless weather (`_`, MDHM) | `_10092345c220s004g005t077r000p000P000h50b09900FICTIONAL PNG WX` | [`images/types_weather.png`](images/types_weather.png) |
| Telemetry (`T#`) | `T#005,199,000,255,073,123,01101001 FICTIONAL PNG TELEM` | [`images/types_telemetry.png`](images/types_telemetry.png) |
| Message (`:` to `P2DEMO-9`, not to the radio) | `:P2DEMO-9 :FICTIONAL PNG MSG` | [`images/types_message.png`](images/types_message.png) |
| Station list (six most recent entries) | list screen | [`images/types_list.png`](images/types_list.png) |

The app detail screen shows the kind (`POS`, `STATUS`, `OBJECT`, `ITEM`, `WX`,
`TELEM`, `MSG`), the symbol name in words for position reports
(`ICON CAR`), coordinates for the position report, and the received
comment/text. The `list` screenshot shows the six-entry `HEARD_N` limit;
receiving a seventh station drops the oldest row.

## Firmware PRs and verification

- Reply-ACK message number preservation:
  https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/266 — **merged** in
  upstream firmware **v1.0.28**. `src/radio/aprs.c` in 1.0.28 keeps the full
  1-5 character message number (including `MM}AA` / `MM}`), so the app's ACK
  copies it exactly; `tests/aprs_host.py` on 1.0.28 reports `PASS`. A radio
  updated to 1.0.28 was confirmed with `!ping` (`v1.0.28-web-...`). The on-air
  reply-ACK bench check is pending because the HackRF/PortaPack was not
  connected when the firmware check was run.
- Background mode on the other side (APRS on B while A is channel/VFO):
  https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/267 — still draft/RFC;
  1.0.28 still runs only `s_mode[s_active]` and pauses dual watch for a mode.
