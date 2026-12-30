# APRS BLE GPS updates

The APRS app accepts position updates from a phone over the firmware's BLE serial link (Nordic UART Service) while it
is open or running as `MODULATION = APRS`. The phone connects only for a short burst, writes one line, and disconnects.
The position is kept in RAM for the next beacon (and for distance calculations); the static `LAT`/`LON` in the app
settings stays the flash default unless **SAVE POS** is on.

Settings (`*` in the APRS app, eight rows at a time; the list screen shows the latest BLE position in blue, next to its age):

| Row | Values | What |
|---|---|---|
| `BLE` | `ON` / `OFF` | **ON** advertises the BLE serial link and accepts fixes (default); **OFF** stops the link (`BT_Init(0)`) and ignores position lines. |
| `FORMAT` | `$GPS` / `NMEA` | `$GPS` accepts only `$GPS,lat,lon` lines and ignores NMEA (default); `NMEA` accepts only valid `$GPRMC`/`$GPGGA` lines with a fix. |
| `SAVE POS` | `YES` / `NO` | **YES** copies each accepted fix into the `LAT`/`LON` settings (saved with the radio settings when the app closes); **NO** (default) leaves them alone. |

These three options are kept in the app's own flash (`OPT_KEY`), separately from the 10-byte APRS settings.

## BLE quiet gating (APRS 1.40)

While the APRS app is open or running as `MODULATION = APRS`, the serial link
is stopped (`BT_Init(0)`) while the radio transmits, while a carrier is open
(`RADIO_Carrier()`), or while a confirmed preamble/frame is active (several
flag pairs within 150 ms; isolated noise flag pairs are not reception). It
stays off for 3 s after the last activity (`BLE_GUARD_MS`); a new carrier or
frame restarts the guard. After 3 s of continuous quiet the app starts the link
again with `BT_Init(gps_rx_cb)`. The link is also stopped before and after
every APRS transmission. Keep the radio's `BLUETOOTH` setting **OFF** so the
core monitor does not run its own advertising beside the app.

## Frequency templates

The `REGION` setting cycles through APRS frequency templates: all three IARU region defaults (R1 144.800,
R2 144.390, R3 144.800 on VHF; R1 432.500 on UHF) and only the countries whose national channel differs from their
region default: BR 145.570, PY 144.930, UY 144.930, JP 144.660, CN 144.640, KR 144.620, TH 145.525, AU 145.175,
NZ 144.575, plus AR 430.930, JP 431.040, AU 439.100 and NZ 432.575 on UHF. Argentina VHF uses the Region 2 144.390
default. `AUTO` follows the radio's REGION item. Choosing a template sets `FREQ`; a saved old country index is
normalized to the matching region/exception entry by its stored frequency.

## Bandwidth and receive

APRS is 1200/2200 Hz Bell 202 AFSK, so when the APRS app starts (foreground, or as `MODULATION = APRS`) it forces
**WIDE FM**: it clears `narrow`/`wfm`, sets the modulation to FM, calls `RADIO_Apply()` and checks the BK4819 filter
register (`REG_43 == 0x3028`), re-applying the wide filter if the radio changed it. The previous VFO settings come
back when the app closes.

Receive uses the BK4819 FSK modem as a 2400 samples/s sampler, the same way TNC BLE does: it syncs on the two
flags at 2 samples a bit (`FSKRX_SetSync(0xFFFC, 0xFFFC)`), decodes both sample streams itself (NRZI, flags, bit
stuffing, FCS) and drains the FIFO every tick (up to 8 polls, each reading one full 4-word batch) so it does not
overflow; while a confirmed preamble/frame (several flag pairs within 150 ms), a transmission or a carrier is active,
redraws are postponed so the FIFO does not overflow mid-frame; isolated noise flag pairs are ignored. After a valid
frame the receiver is re-armed immediately. The FSK receive path is experimental on this radio.

## Radio side

1. Pair the phone once (the default firmware, `ENABLE_BT_PAIRED_ONLY=1`, only lets paired hosts use the serial link):
   - On the radio: MENU → BLUETOOTH → **BT SERIAL**, press **5** (pairing mode). The radio shows `PAIRING ON` and the
     six-digit code when the phone asks.
   - On the phone: Settings → Bluetooth → pair with the radio (name: MENU → SYSTEM → RADIO NAME); enter the code shown
     on the radio. Leave BT SERIAL with EXIT.
   - Keep **BLUETOOTH ON** off after pairing: the APRS app starts the serial link itself while it is open / in APRS
     mode. With BLUETOOTH ON the radio uses a private changing address and the core monitor also uses the link; the
     APRS app still takes the receive handler while active, but the own-address mode is simpler for fixed-address
     clients.
2. Open **APRS** (or set a side's `MODULATION` to `APRS`). The app advertises the serial service:

   | | UUID |
   |---|---|
   | Service (Nordic UART) | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
   | RX (phone writes to the radio) | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` |
   | TX (radio notifies, not needed here) | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` |

3. When a fix is accepted the app list shows `Callsign: xxxx` in yellow under the stations and, below it in blue, our position
   and its age together (for example `DDMM.mmN/DDDMM.mmW 3M`, DDMM.mmN/DDDMM.mmW without the leading zero of the
   longitude; the 5x7 font has no degree sign and 21 columns hold both). Until then the static `LAT`/`LON` from the
   settings is used.

## Payload

One line per update; ATT writes are split into 20-byte chunks by the client, the radio joins them.

```text
$GPS,<latitude>,<longitude>\n
```

`latitude` and `longitude` are signed decimal degrees (for example `$GPS,<signed-lat>,<signed-lon>`). The radio converts
them to APRS `DDMM.mmN/DDDMM.mmW` in 1/100 minute (about 18 m) for the beacon and checks the ranges.

With `FORMAT = NMEA` (minimal NMEA 0183 support, no `malloc`, checksum after `*` ignored) these are accepted instead:

- `$GPRMC,hhmmss.ss,A,ddmm.mmmm,N/S,dddmm.mmmm,E/W,...` — needs status `A` and valid `N/S`/`E/W`;
- `$GPGGA,hhmmss.ss,ddmm.mmmm,N/S,dddmm.mmmm,E/W,<quality>,...` — needs fix quality `1`–`8` and valid `N/S`/`E/W`.

A `$GPS` line without the trailing newline is also committed once the input has been idle for 200 ms (with
`FORMAT = $GPS`); a newline is still recommended. Invalid lines, lines of the other format and lines without a fix are
ignored and leave the previous position in place.

## Option 1: Web Bluetooth page (PWA) + MacroDroid

`index.html` in this folder is self-contained (no external resources). Serve it from any **HTTPS** origin (Web
Bluetooth requires a secure context; `localhost` works for testing) and open it in **Chrome or Edge on Android**
(Web Bluetooth is not available in iOS Safari).

1. On the phone with the radio paired and the APRS app/mode active, open the page once and tap **Connect & send** (or
   **Use GPS & send**). Allow location and Bluetooth; select the radio in the browser chooser. This stores the
   device permission for the next step. The page writes `$GPS,lat,lon\n` and disconnects.
2. MacroDroid macro, trigger **Interval** (for example every 5 or 10 minutes):
   - **Force Location Update** — block next actions until complete, timeout 10 s, output dictionary variable `loc`
     (keys `lat`, `lon`, `uncertainty`, `link`).
   - **Open Website** — `https://YOUR-HOST/gps_ble/index.html?lat={v=loc[lat]}&lon={v=loc[lon]}&auto=1`.
     With `auto=1` the page looks for the previously permitted device (`navigator.bluetooth.getDevices()`) and sends
     without showing the chooser; if the browser refuses that, it logs an error and the page's button does it by hand.
3. The page also has `Use GPS & send` for a manual test: it calls `navigator.geolocation.getCurrentPosition()` with
   high accuracy and sends the result.

Caveat: Chrome may require the tab in the foreground or a user gesture for the first connection; the automatic
MacroDroid path is not hardware-tested on a phone. If the browser cannot pair or auto-connect, pair the radio first as
above and use Option 2.

## Option 2: MacroDroid + an intent-capable BLE terminal

The Play Store **Serial Bluetooth Terminal** has no external "send" intent. Use the free open-source
[SteinOv/SimpleBluetoothLeTerminal](https://github.com/SteinOv/SimpleBluetoothLeTerminal) (`tasker-integration`
branch; APK in its releases), which speaks the Nordic UART Service above and accepts `command=connect/send/disconnect`
intents:

- Component for all three: package `de.kai_morich.simple_bluetooth_le_terminal`, class
  `de.kai_morich.simple_bluetooth_le_terminal.SerialService`.
- Connect: `command=connect`, `macAddress=<radio's BLE address>`, `reconnectTimeout=2000` (ms).
- Send: `command=send`, `text=$GPS,{lat},{lon}\n` (include the newline; a `$GPS` line is also committed after 200 ms
  idle).
- Disconnect: `command=disconnect`.

Find the radio's address with a BLE scanner (nRF Connect) while the APRS app is advertising; it is the radio's stable
own address (same after restarts).

MacroDroid macro (trigger **Interval**, e.g. every 5 or 10 minutes):

1. **Force Location Update** — block, timeout 10 s, output dictionary `loc`.
2. **Send Intent** — target **Service**, package/class above, extras `command=connect`, `macAddress=<address>`.
3. **Wait Before Next Action** — about 2 s (connection interval plus service discovery).
4. **Send Intent** — target **Service**, same package/class, extras `command=send`,
   `text=$GPS,{v=loc[lat]},{v=loc[lon]}\n` (MacroDroid magic text; newline optional for `$GPS`).
5. **Wait Before Next Action** — about 0.5 s.
6. **Send Intent** — target **Service**, same package/class, extra `command=disconnect`.

Notes: Android may restrict starting a background service from another app on recent versions; if the service intent
is refused, open the terminal once or use the Tasker/Locale BLE plugin (`nl.steinov.bletaskerplugin`) from MacroDroid's
**Tasker/Locale Plugin** action. This path was not hardware-tested on Android either; the radio side was tested with a
Linux BLE client (bleak) writing the same payload to the Nordic UART RX characteristic.
