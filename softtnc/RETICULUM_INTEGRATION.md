# Soft TNC + Columba + HackRF Reticulum integration report

Handoff report for the 2026-12-31 radio-only Reticulum integration work.
It covers the tests, observed results, artifacts, known problems and pending
work. The radio app under test is **Soft TNC** (`softtnc/`), not the separate
RNS TNC app; the host-side Reticulum interface and bench bridge listed below
were reused as PC tools. Previous Soft TNC work is in
[`odd/tasks/softtnc-cpu-perf.md`](../odd/tasks/softtnc-cpu-perf.md).

## Goal and final topology

The phone Columba client and the PC main Reticulum instance must exchange
Reticulum/LXMF traffic only over AX.25/radio, with no Wi-Fi/TCP shortcut
between them:

```
Phone (Android, Columba 2.4.17-beta)
  └─ local TCP KISS client 127.0.0.1:5005, kiss_framing=true
       └─ com.piter.blekiss helper app (background foreground service)
            └─ BLE NUS (random address, notifications + 20-byte writes)
                 └─ UV-5R Mini: Soft TNC 0.93, 144.390 VFO, BT TX ALLOWED
                      └─ 144.390 MHz FM Bell 202 AFSK / AX.25 ~~~ air ~~~
                           └─ HackRF One: hackrf_tnc.py KISS TCP bridge :5006
                                └─ PC main Reticulum (~/.reticulum)
                                     UV5RInterface socket://127.0.0.1:5006
```

The phone has exactly one enabled Reticulum interface (`Baofeng BLE`); PC
`~/.reticulum/config` has exactly one enabled interface (`[[HackRF TNC]]`).
Phone interface discovery is off and Columba's propagation relay was cleared
so Reticulum does not route traffic over the internet/backbone.

The MacroDroid macro `APRS GPS BLE` (source in
[`../aprs/android/APRS_GPS_BLE.macro`](../aprs/android/APRS_GPS_BLE.macro))
was disabled on the phone before the tests; Bluetooth was re-enabled
afterward. The phone UI showed `(Desactivado)`.

## Versions and hardware

| Item | Value |
| --- | --- |
| Radio | UV-5R Mini, Soft TNC 0.93 optimized binary 17444 B (`/tmp/opencode/softtnc-opt.bin`, built from repo `softtnc/` at `c611db8`), firmware `v1.0.29b-web-9269a36c-c2f2b67c0` |
| Radio serial | `/dev/ttyUSB0` (115200 8N1, K1 cable) |
| Radio radio settings | `144.390 VFO STD+`, Bluetooth ON, `BT TX ALLOWED` (key `0` pressed) |
| Radio BLE | advertised name `UV5R TNC`, random address `<radio-random-ble-address>` (redacted); NUS service `00000001-ba2a-46c9-ae49-01b0961f68bb`, phone-write `...0002...`, notify `...0003...` |
| Phone | Motorola edge 2024 (ADB test device; LAN address not used for Reticulum) |
| Columba | `network.columba.app` 2.4.17-beta |
| Phone helper | `com.piter.blekiss` ("BLE KISS Bridge"), APK `build/bridge.apk` 16805 B |
| PC | Python 3.14.4, RNS 1.6.2, LXMF 1.3.2, `rnsd` 1.6.2 |
| HackRF | HackRF One on USB, `libhackrf.so.0`; bridge at 144.390 MHz, tx-gain 8, rx-lna 16, rx-vga 8 |
| PC Reticulum config | `~/.reticulum/config` (backup `~/.reticulum/config.bak-softtnc`) |

## Artifacts

### Repo artifacts used

| Path | Role |
| --- | --- |
| `softtnc/softtnc.c` | Optimized Soft TNC 0.93 source (`c611db8`); AX.25 max KISS payload is 254 B (`AX25_MAX_FRAME=256` including 2 B FCS), max TX queue 4 frames |
| `softtnc/softtnc_ble.c`, `softtnc/softtnc_ble.h` | BLE NUS KISS output/input path |
| `softtnc/manifest.json`, `softtnc/softtnc.png` | Soft TNC app packaging/icon |
| `rns_tnc/host/uv5r_interface.py` | Repo host interface on this branch (supports config `mtu`; this branch's copy does not contain the fragmentation patch) |
| `rns_tnc/host/config-snippet.rns` | Reference RNS interface config; actual PC config below differs (socket bridge, MTU 254, fragment false) |
| `rns_tnc/host/ble_bridge.py`, `rns_tnc/host/tnc_probe.py` | Existing PC BLE/KISS bench tools; not used for the final phone path, but kept as reference |
| `rns_tnc/README.md` | Existing RNS TNC app/host documentation |
| `odd/tasks/softtnc-cpu-perf.md` | Prior Soft TNC optimization and hardware verification evidence (`e2012dd`, `c611db8`, docs `60008e0`, `5f1f266`, `b91daf9`, `9f36124`) |
| `aprs/android/APRS_GPS_BLE.macro`, `aprs/android/README.md` | MacroDroid GPS-over-BLE macro that was disabled on the phone during testing |

SHA-256 of the repo files inspected/copied for the bench:

```
0abf20ddbd218d439520beb3651f75bfd501626ab27663d8b0c5b4a284c31492  softtnc/softtnc.c
574160976d947d3f98e941c210fbac7fe3eaa9f98d627ae0e74f30ff5f4e0f40  rns_tnc/host/uv5r_interface.py
1953e74795e7af1eafebf6b57bfcf697a21c965cb69fc800fe8c5fb191272528  rns_tnc/host/config-snippet.rns
dc069c55365bdfbf6e1762d7f097c0afcbf07216f825580970d529e50c0c8d00  rns_tnc/host/ble_bridge.py
bd6609183b49c1195bcb7b638f792e6407e118568363643b74496d0eae4fade4  rns_tnc/host/tnc_probe.py
```

### External artifacts used (not yet committed to this repo)

| Path | Role / modifications |
| --- | --- |
| `~/.reticulum/interfaces/UV5RInterface.py` | Installed runtime interface; SHA-256 `7ffd5025c5a74d98e53a3d587b66f288c48cdefaa6a70bc8282547befaee91fb`. Supports config `mtu` and optional `fragment` (`UVF1` 9-byte header, `FRAG_MAX_FRAME=180`). Differs from both this branch's repo file and `feat/rns-tnc-host-fragmentation` (`2d71607`); must be reconciled before upstreaming |
| `~/Documents/code/rns-tnc/validation/hackrf_peer/hackrf_tnc.py` | HackRF Bell 202 KISS TCP bridge (port 5006), SHA-256 `8f85288efbbd95887836702b760c0fc349fa9ef7710bb8ffd6f4b37874b61a9d` after changes below; uses `afsk202.py` and `hackrf_lib.py` from the same directory |
| `~/Documents/code/rns-tnc/validation/hackrf_peer/{afsk202.py,hackrf_lib.py,rns_node.py,bench.py,tests/}` | Modem/hardware tests and isolated-node helpers from the earlier bench; `afsk202.py` checks AX.25 FCS on received frames |
| `~/Documents/code/blekiss/src/com/piter/blekiss/MainActivity.java` | Phone helper BLE NUS ↔ TCP KISS bridge; SHA-256 `91169db1cbb47877c85302e2e86ff532eb2f2f95cf7d24540bd9be5e43df22a6` |
| `~/Documents/code/blekiss/src/com/piter/blekiss/KeepAliveService.java` | Android foreground service (`connectedDevice`) keeping the bridge process alive; SHA-256 `e58453bd2ccc5df5324f137a071286f0edeea7786837c8ffd61f04b8cec9ba42` |
| `~/Documents/code/blekiss/AndroidManifest.xml` | Helper manifest; SHA-256 `584d96aeb47003ab8e1dfc2fab3b2969739292a23d90186f7a564e10e0d2b178`; `minSdk 26`, `targetSdk 34`, permissions `BLUETOOTH_CONNECT/SCAN`, `INTERNET`, `FOREGROUND_SERVICE`, `FOREGROUND_SERVICE_CONNECTED_DEVICE`, `POST_NOTIFICATIONS` |
| `~/Documents/code/blekiss/build/bridge.apk` | Installed helper APK (signed with local debug keystore; do not commit keystore) |
| `/tmp/opencode/*.py` | Ephemeral bench scripts, not in repo: `pc_main_announce.py`, `pc_main_listen.py`, `pc_main_comm.py`, `pc_lxmf_send.py`, `pc_lxmf_wait_send.py`, `pc_lxmf_wait_send_dbg2.py`, `pc_lxmf_recv.py`, `pc_path_test.py`, `rad.py`, `ui.py`, `capture_radio_kiss.py`, `serial_log.py`, `sniff_helper.py`, `sniff2.py` |
| `/tmp/opencode/softtnc-opt.bin` | Installed optimized Soft TNC 17444 B binary |

### External changes made to `hackrf_tnc.py`

Two functional changes were needed for this integration:

```diff
-PAYLOAD_MAX = 224
+PAYLOAD_MAX = 254

 # HackRFTNC.__init__
-threshold_factor: float = 3.0, tx_guard: float = 0.0,
+threshold_factor: float = 3.0, tx_guard: float = 0.0,
+tx_gap: float = 0.0,
 ...
 self.tx_guard = tx_guard
+self.tx_gap = tx_gap

 # _tx_loop finally
 if not self._stop.is_set():
     self._start_rx()
+    if self.tx_gap > 0:
+        time.sleep(self.tx_gap)
 with self._busy_lock:
     self.air_busy = False
 self._send_ready()

 # argparse
+ap.add_argument("--tx-gap", type=float, default=0.0)
```

The running bridge used `--tx-gap 1.5`. The gap keeps `air_busy` true and
delays KISS READY after `TX_DONE`, giving the radio/phone time to finish
forwarding over BLE before the next PC frame is launched.

### PC main configuration used

`~/.reticulum/config`:

```ini
[reticulum]
  enable_transport = no
  share_instance = yes
  instance_name = default

[logging]
  loglevel = 4

[interfaces]
  [[HackRF TNC]]
    type = UV5RInterface
    interface_enabled = True
    port = socket://127.0.0.1:5006
    speed = 115200
    txdelay = 300
    persistence = 63
    slottime = 300
    txtail = 30
    flow_control = True
    flow_control_timeout = 12
    fragment = False
    mtu = 254
```

`fragment = False`: the phone side is Columba's plain TCP KISS interface,
which has no `UVF1` reassembly; fragments sent by the PC interface would be
dropped/unusable on the phone. MTU 254 matches the Soft TNC hard payload cap.

### Phone configuration used

- Columba interface `Baofeng BLE`: TCP Client, host `127.0.0.1`, port `5005`,
  KISS Framing ON, status `Online`. It is the only configured interface.
- Interface Discovery: off.
- MacroDroid `APRS GPS BLE`: disabled `(Desactivado)`.
- Settings → Message Delivery & Retrieval: default method `Direct (Link-based)`;
  `Retry via Relay on Failure` OFF; `My Relay` = `Use specific relay` with no
  specific relay selected; `Auto-retrieve from relay` OFF. Last sync had been
  ~28 minutes earlier before disabling relay auto-retrieve. This stopped
  repeated 83-byte path requests to unreachable propagation nodes over radio.

### Radio/host launch commands used

```sh
# PC HackRF bridge (modified bench script)
~/.local/share/pipx/venvs/sbapp/bin/python -u \
  ~/Documents/code/rns-tnc/validation/hackrf_peer/hackrf_tnc.py \
  --port 5006 --freq 144390000 --tx-gain 8 --rx-lna 16 --rx-vga 8 --tx-gap 1.5

# PC main Reticulum daemon
~/.local/bin/rnsd --config ~/.reticulum

# Phone helper (foreground service starts from MainActivity)
adb shell am start -n com.piter.blekiss/.MainActivity \
  --es mac <radio-random-ble-address> --ei port 5005
```

During the final verified run, `rnsd` (PID 1729543) connected to the bridge
at port 5006, and both were left running. `radio` counters at rest after the
tests were `RX 74 BT+ 74 TX 69`.

## Tests and results

### 1. Earlier Soft TNC baseline (already documented)

From `odd/tasks/softtnc-cpu-perf.md`:

- Host equivalence passed: optimized `tw_afsk_sample` matched baseline
  `AFSK_Sample` state/energies bit-for-bit over 30000 samples at fs=24000 and
  fs=12000; drain rewrite matched old expressions over 200000 random cases.
- Build: 17444 B optimized vs 17496 B baseline (52 B smaller), built with
  firmware 1.0.28 toolchain; emulator test `tests/oldapps_emu.mjs --only
  softtnc` passed; interactive emulator open/MENU/exit passed.
- Radio test: installed 17444 B Soft TNC 0.93 on the radio; opened and exited
  cleanly.
- Radio + HackRF APRS test: HackRF TX at 144.800 decoded by Soft TNC and read
  exactly over `/dev/ttyUSB0` (payload `>SOFTTNC CPU RX 2`); reverse serial
  KISS TX at 144.390 decoded by HackRF with valid FCS and exact payload.
- Two isolated Reticulum nodes + radio + HackRF: announce B→A (HackRF TX →
  radio RX) OK on attempt 1, A→B (radio TX → HackRF RX) OK on attempt 2;
  radio counters `RX 1 KISS 1 TX 2`.

### 2. Phone helper and BLE transport

- Helper connects to the Soft TNC's BLE NUS using the **random** address
  `<radio-random-ble-address>`. Connecting with the public address type failed with
  GATT status 147; `BluetoothDevice.ADDRESS_TYPE_RANDOM` succeeded.
- Service discovery found `00000001-ba2a-46c9-ae49-01b0961f68bb` with both
  RX/write and TX/notify characteristics; notification descriptor write
  returned status 0; helper logged `BLE NUS ready`.
- TCP server listened on `127.0.0.1:5005`. Forwarding BLE notifications to a
  TCP client was verified with `adb forward tcp:15005 tcp:5005`: the client
  read raw KISS bytes from the radio.
- Phone → radio write path: 20-byte ATT writes initially failed with
  `WRITE_TYPE_DEFAULT` (`writeCharacteristic ret=false` loops); switching to
  `WRITE_TYPE_NO_RESPONSE` with callback wait (500 ms) succeeded.
- Synthetic phone TX tests through the helper + BLE + radio:
  - 181-byte payload: radio transmitted; bridge decoded `RX_FRAME len=181`
    (payload `0x66...`).
  - 234-byte and 240-byte payloads: initially not decoded because bridge
    `PAYLOAD_MAX` was 224; after raising it to 254, bridge decoded
    `RX_FRAME len=234` and `RX_FRAME len=240`.
- Android background freezing: without a foreground service, the helper
  process stayed alive but stopped logging/accepting TCP (threads frozen);
  adding `KeepAliveService` (`foregroundServiceType=connectedDevice`,
  notification channel) kept the bridge responsive while Columba was in
  front. Verified `isForeground=true foregroundId=1 types=0x00000010`.
  A temporary global setting `cached_apps_freezer=disabled` was used during
  debugging and then deleted; the foreground service is the durable fix.

### 3. PC → phone announce path

- PC main Reticulum test node `rnstest.node` destination
  `146ce8b4eefdfdc61e09954cbac287e6`: announce payload 181 B was transmitted
  by the HackRF bridge; the radio serial capture showed a 182 B KISS frame
  (payload + port/command framing) with that destination.
- PC LXMF destination `5c211960f2307c230128cfd2931aadea` (display name
  `PC-MAIN`): bridge sent 213-byte announce frames (`TX_START len=213`,
  `TX_DONE ... elapsed=1.78`).
- Phone log confirmed reception after radio/BLE path:
  `MessageCollector: Processing announce: destHash=5c211960f2307c23,
  identityHash=92978844b4571875`, learned peer name, posted notification.
- PC test script `pc_main_comm.py` received phone-side announces once the
  phone's transmission path was fixed.

### 4. Phone → PC announce path

- Phone LXMF announce payload is 229 B (`21 00 6e164dde...`), app data
  includes the phone display name; phone lxst.telephony announce payload is 185 B
  (`01 00 07536bb6...`). Phone `Send Test Announce` UI button emits these
  frames via helper → BLE → Soft TNC.
- Initial blocker: HackRF bridge had `PAYLOAD_MAX = 224`, so 229-byte frames
  were discarded during decoding; PC's `UV5RInterface` also had
  `_rx_cap = air_mtu = 224`, truncating a 229-byte frame before RNS could
  process it. Raising bridge `PAYLOAD_MAX` to 254 and PC config `mtu` to 254
  fixed both.
- Verified PC listener outputs after fix:
  `RX_ANNOUNCE 6e164dde71e78269744f90ef0ef40482` (phone LXMF announce) and
  `RX_ANNOUNCE 07536bb6801fdbf22845c00834b28411` (lxst.telephony).
- Radio serial/BLE and bridge logs matched: phone announce 229 B and
  lxst 185 B arrived as exact `RX_FRAME` payloads; helper observed the same
  bytes in BLE notifications (`onValue len=20` chunks).

### 5. Bidirectional LXMF over radio (success)

PC → phone:

- PC script waited for phone announce, slept 8 s to let phone TX finish, then
  sent LXMF direct message to phone destination `6e164dde...` from PC-MAIN
  with content `Hola desde PC por HackRF AX25`, title `Prueba radio`.
- Frames observed on the bridge:
  - PC link request: `TX_START len=86`, `TX_DONE ... elapsed=0.92`.
  - Phone link proof: `RX_FRAME len=118` starting `0f00<16-byte link id>...`.
  - PC link RTT packet: `TX_START len=83`.
  - PC LXMF message packet: `TX_START len=227`.
  - Phone delivery proof: `RX_FRAME len=115` starting `0f00...`.
- PC RNS log: `Destination confirmed link MTU of 254 B`, `Link <...>
  established ... RTT is 3s, 440ms`, `Received delivery notification`,
  `Delivery has occurred ... removing from outbound queue`, state
  `DELIVERED` (8).
- Phone log: `Received new message #1 from 5c211960f2307c230128cfd2931aadea`,
  `Message saved to database`, UI chat shows `PC-MAIN` and
  `Hola desde PC por HackRF AX25`.

Phone → PC:

- Message sent from Columba UI chat to `PC-MAIN` (text typed through
  `adb input text` was garbled to `Hla es oum X5`; the transport result is
  valid, the text corruption is an ADB input artifact).
- Bridge observed phone-originated `RX_FRAME len=211` starting
  `00005c211960f2307c230128cfd2931aadea...` (phone → PC LXMF), then PC
  response `TX_START len=83`/`TX_DONE ... elapsed=0.90`.
- PC listener (LXMF router, identity `pc_lxmf_identity`) printed:
  `RX_MESSAGE from 6e164dde71e78269744f90ef0ef40482 title= content= Hla es oum X5`.
- Phone log: `Outbound processing for <LXMessage ...> to <5c211960...>`,
  `Received delivery notification ... state=8, method=1, desired=1`,
  `Delivery status update ... -> DELIVERED`, UI showed `✓✓`.
- This proves both directions carry Reticulum/LXMF over radio only; the
  phone ↔ PC network path used only the helper's local TCP socket and
  BLE/HackRF RF, not Wi-Fi.

### 6. Relay/path-request traffic cleanup

- Before disabling relay settings, phone emitted repeated 83-byte path
  requests to propagation nodes (`63afae8725918c675a41d68f5fc4969c`,
  `562ff91660659fc89a5dab7212b87fde`) over the radio. These are internet
  propagation-node attempts and waste airtime/airtime collisions.
- After setting `Retry via Relay on Failure` OFF, `Use specific relay`
  selected with no relay, and `Auto-retrieve from relay` OFF, no new relay
  path requests were observed and radio counters stayed stable at
  `RX 74 BT+ 74 TX 69`.

## Problems found and resolutions

1. **Columba lacks a native generic Baofeng BLE KISS interface.** It only
   exposes Auto Discovery, TCP Client (with KISS framing), BLE-mesh, RNode
   LoRa, and Paste configuration for known types. Resolution: local helper
   app `com.piter.blekiss` translates BLE NUS ↔ TCP KISS; Columba uses TCP
   Client with KISS Framing.
2. **BLE address type.** Public address type fails with GATT status 147 on
   this Soft TNC; use `ADDRESS_TYPE_RANDOM` (random address changes if the
   radio advertises a new identity; helper currently hardcodes
   `<radio-random-ble-address>`).
3. **BLE write mode.** `WRITE_TYPE_DEFAULT` produced `writeCharacteristic
   ret=false` retries; `WRITE_TYPE_NO_RESPONSE` with callback wait works.
   Current helper chunks at 20 bytes and waits up to 500 ms per chunk.
4. **Android background freeze.** The helper must be a foreground service
   (`connectedDevice`), otherwise background cached-process freezing stops
   its TCP accept/BLE threads silently. `KeepAliveService` is the fix; the
   temporary `cached_apps_freezer=disabled` setting was removed.
5. **HackRF bridge payload cap.** `PAYLOAD_MAX=224` in `hackrf_tnc.py`
   rejected 229-byte phone announces (and 234/240-byte synthetic tests) at
   the decoder boundary. Raised to 254 to match Soft TNC `AX25_MAX_FRAME`
   (256 incl. 2 B FCS).
6. **PC interface RX cap/MTU.** `UV5RInterface` with `mtu=224,
   fragment=False` silently clipped incoming KISS payloads to 224 bytes, so
   the 229-byte phone announce never reached RNS. Changed PC config to
   `mtu=254, fragment=False`; link negotiation then reported `254 B`.
7. **Fragmentation incompatibility.** The installed `UV5RInterface.py`
   supports `UVF1` fragmentation, but the phone's Columba TCP KISS interface
   cannot reassemble `UVF1` fragments. `fragment=False` is required on the
   PC side for this phone path; the installed interface file also differs
   from the repo copy on this branch and from
   `feat/rns-tnc-host-fragmentation` (`2d71607`). Reconcile before merge.
8. **Reticulum test-script identity mistake.** A PC test script created the
   phone destination with the PC identity instead of the phone's identity
   from `received_announce`, producing `Invalid link proof signature`.
   Using `announced_identity` from the phone's announce fixed link proof
   validation. Also the phone LXMF destination observed in announces/UI is
   `6e164dde71e78269744f90ef0ef40482`; do not assume arbitrary hashes from
   logs are destination hashes.
9. **Half-duplex collision / timing.** PC frames sent immediately after
   phone announce/proof sometimes landed while the radio/phone was still
   forwarding over BLE, losing the frame. Added bridge `--tx-gap 1.5` (delay
   READY and `air_busy` release after TX_DONE) and an 8 s test wait after
   phone announce. Remaining risk: the HackRF bridge has no carrier-sense
   listen-before-talk during phone transmissions; collisions can still
   happen if both sides key simultaneously.
10. **TNC maximum frame length.** Soft TNC's `kiss_byte`/`kiss_frame_end`
    caps payload at 254 B (`AX25_MAX_FRAME=256` including FCS); larger KISS
    frames are rejected (`TX: BAD FRAME`/dropped). PC interface now clamps
    to 254; phone Columba TCP interface has no equivalent cap and larger
    LXMF messages/attachments need testing or fragmentation/reassembly.
11. **Unreachable propagation-node traffic.** Columba's default relay
    auto-selection and auto-retrieve produced radio path requests to
    internet relays. Disabled as described above; keep disabled for
    radio-only bench runs.
12. **Minor test noise.** ADB `input text` garbled the phone→PC test
    message; logcat ring buffer/background app freezing made early helper
    logs easy to lose; use the helper foreground service and longer logcat
    windows for future debugging. Do not use broad `pkill -f` patterns that
    match the active shell command; use PID files/exact PIDs.

## Pending work / suggested next steps

- Preserve the two external artifacts in the repo (without debug keystore or
  build outputs): import `com.piter.blekiss` source under a clear path (for
  example `rns_tnc/android/blekiss/`) and import the modified HackRF bridge
  (`hackrf_tnc.py` + `afsk202.py`/`hackrf_lib.py` or a documented patch)
  under `rns_tnc/bench/` or `rns_tnc/host/` so the integration is
  reproducible from the repo alone.
- Reconcile `~/.reticulum/interfaces/UV5RInterface.py` (SHA-256
  `7ffd5025...`) with `rns_tnc/host/uv5r_interface.py` on this branch and
  `feat/rns-tnc-host-fragmentation`; decide whether fragmentation support
  should be merged/hidden behind config or removed for phone compatibility.
- Add an automated integration script/test in the repo covering: PC announce
  → phone RX, phone announce → PC RX, and bidirectional LXMF small message
  delivery over the BLE helper + HackRF bridge; include the 254-byte MTU and
  tx-gap requirements.
- Test larger LXMF messages/resources and phone-initiated messages with
  non-ASCII/long text, confirming the 254 B TNC cap and whether Columba
  needs an interface-side MTU/fragmentation setting.
- Improve half-duplex reliability: add carrier-sense/listen-before-talk to
  the HackRF bridge before TX (or reduce announce/retry collisions), and
  consider exposing tx-gap as a documented bench config.
- Consider a native Columba or Reticulum interface for the Baofeng BLE
  modem; the helper app works but is an extra foreground service with a
  hardcoded random address and ADB-installed build.
- Make the HackRF bridge and `rnsd` startup repeatable (service/unit or
  documented wrapper script); currently they are manually launched and were
  left running during verification.
- Re-run the final integration without the temporary test settings and
  document a clean boot sequence (radio Soft TNC open on 144.390 → helper
  foreground → Columba interface online → bridge → `rnsd`).

## Reproduction checklist

1. Radio: open Soft TNC 0.93 on `144.390 VFO`; Bluetooth ON; press `0` until
   `BT TX ALLOWED`; keep battery charged/sleep disabled for bench.
2. Phone: MacroDroid `APRS GPS BLE` disabled; launch `com.piter.blekiss`
   with MAC `<radio-random-ble-address>` and port `5005`; confirm notification and
   `BLE NUS ready` / TCP ready in `adb logcat -s BleKiss`.
3. PC: start modified `hackrf_tnc.py` with `--port 5006 --freq 144390000
   --tx-gain 8 --rx-lna 16 --rx-vga 8 --tx-gap 1.5`; start `rnsd --config
   ~/.reticulum`; confirm bridge log `KISS client connected` and `rnsd`
   loaded `UV5RInterface`.
4. Phone Columba: only `Baofeng BLE` TCP `127.0.0.1:5005` KISS framing ON;
   discovery off; relay auto-retrieve/retry off; send test announce and
   verify PC listener receives `6e164dde...` and `07536bb6...`.
5. Send LXMF both ways and check the phone log `Received new message`,
   `Delivery status update ... DELIVERED`, bridge `TX_START`/`RX_FRAME`, and
   radio counter increments.
