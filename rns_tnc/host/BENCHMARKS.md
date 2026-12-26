# RNS TNC host interface — RF bench, fragmentation and Sideband/LXMF tests

Detailed record of the two-node RF validation of the UV-5R Mini RNS TNC app
(`rns_tnc`) and `host/uv5r_interface.py` against a HackRF One emulated TNC
peer. Tests were run on 2026-12-25/26 on one PC using RF only.

## 1. Test hardware and software

- **Radio**: Baofeng UV-5R Mini (NRFB, BK4819 `REG_00 = 0x4829`, firmware
  `v1.0.26-web-9269a36c-cbcbdbe`), with RNS TNC app v0.5 installed, cable
  `/dev/ttyUSB0` at 115200 8N1, `CABLE` host link, `SINGLE VFO`, `SLEEP OFF`,
  `AUTO LOCK ON`. The app screen showed `RX 1200/2200` (Bell 202).
- **Emulated peer**: HackRF One (libhackrf 2026.01.3, firmware 2.4.0) at
  2 MS/s, half-duplex RX/TX, same PC. The bridge speaks the same KISS dialect
  as the radio app (`PAYLOAD_MAX = 224`, KISS READY flow control) over
  `socket://127.0.0.1:5006`.
- **Modem**: Bell 202 AFSK 1200/2200 Hz, 1200 baud, FM deviation 3 kHz, HDLC
  flags, bit stuffing, NRZI, CRC-16/X.25 FCS. The radio app appends/checks
  the FCS; the bridge strips/adds it at the host boundary.
- **Reticulum stack**: RNS 1.6.2, LXMF 1.3.2, Sideband 2.3.2 (`sbapp` in a
  Python 3.14 pipx venv). Two isolated nodes (`enable_transport = no`,
  `share_instance = no`, separate config/storage):
  - **A** = radio via `UV5RInterface` on `/dev/ttyUSB0`.
  - **B** = HackRF bridge via `UV5RInterface` on
    `socket://127.0.0.1:5006`.
- **Frequencies tested**: VHF 144.390 MHz and UHF 432.500 MHz (VFO changed
  with the radio's serial monitor; app reopened at each frequency).
- **Bench-only config knobs**:
  - `fragment = True`, `mtu = 224`, `flow_control = True`,
    `txdelay = 300`, `persistence = 63`, `slottime = 300`, `txtail = 30`.
  - `flow_control_timeout = 12` (default 5 s) because the half-duplex HackRF
    bridge waits up to 5 s after a radio transmit before its next TX; the
    stock 5 s watchdog otherwise unlocked early and overran the radio's
    one-frame queue.
  - `announce_cap = 100` (interface section) only to speed announce/path
    recovery in the bench; production should keep Reticulum's default cap.

### Message test method (`SidebandCore`)

Two isolated `SidebandCore` processes (same version as Sideband desktop)
exchanged encrypted LXMF messages. Content was a deterministic pseudo-random
printable string of the requested length (seeded per length/attempt so
zlib compression does not hide the message size), sent with
`core.send_message(..., propagation=False)`. The sender emitted
`sha256(content)` at send time; the receiver computed `sha256(received)`
in the LXMF delivery callback and compared hashes. `received == send sha`
is the PASS condition. Sending sideband-to-sideband keeps RNS/LXMF/Sideband
completely unmodified; the radio app and `UV5RInterface` are transparent.

## 2. Reticulum/LXMF MTU layering (verified against RNS 1.6.2 source)

- **Global network MTU** is `RNS.Reticulum.MTU = 500` (class constant; in
  1.6.2 it is not parsed from `[reticulum]` config).
- **Links** negotiate their MTU from the interface: `Link` sends
  `signalling_bytes(nh_hw_mtu, mode)` (`RNS/Link.py:402-406`) and
  `Transport` clamps to the interface `HW_MTU` for `FIXED_MTU` interfaces
  (`RNS/Transport.py:2946-2956`). Link MDU is derived from that MTU
  (`RNS/Link.py:625-626`); at MTU 224 the MDU is **143 B**, so a Resource
  link packet is at most about **207 B** on air (header + token overhead).
- **Non-link packets** (announces, opportunistic LXMF single packets, path
  requests) are sized by the global MTU 500. Reticulum Resource fragments
  *below LXMF over links*; plain single packets are **not** fragmented by
  Reticulum.
- **Interface-level fragmentation** (`fragment = True`) is therefore needed
  for this radio:
  - The interface declares `HW_MTU = 224` and `FIXED_MTU = True`, so Reticulum
    natively negotiates 224 B links and Resources split into 143 B parts
    (each part a single <=207 B air packet). The interface does **not**
    pretend links are 500 B.
  - It accepts upper-layer packets up to the standard global MTU (500 B) and
    splits every upper packet larger than **180 B** into `UVF1` fragments
    (`FRAG_MAX_FRAME = 180`), reassembling them at the peer interface before
    calling `owner.inbound()`. This covers announces (~224 B), opportunistic
    LXMF packets (>224 B) and link packets above 180 B (advertisement 195 B,
    resource part 207 B).
  - Fragment header (9 B): magic `UVF1`, index(1), total(1), message id(1),
    original length(2 big-endian). Frames below 16 B payload are padded
    because the radio app RX drops air frames under `AX25_MIN_FRAME` (18 B
    payload + FCS).
  - `Transport.preprocess_inbound()` rejects raw packets larger than
    `interface.HW_MTU`; for a reassembled packet above the air MTU the
    interface exposes `HW_MTU = RNS.Reticulum.MTU` only on the delivering
    thread (a thread-local property) during `owner.inbound()`. Link
    negotiation on other threads still sees 224.
  - Both ends of a link must run `fragment = True` (otherwise one side sends
    UVF1 fragments the other side cannot reassemble).
  - Upper layers RNS/LXMF/Sideband are untouched. Sideband's display name is
    empty in the bench so its announce stays exactly 224 B.
- **Evolution during the bench**:
  - First implementation presented `HW_MTU = 500` to Reticulum and split
    >224 B packets. Link Resources then had 483 B parts split into 3 air
    frames (224 + 224 + 46). On VHF the per-frame loss made the 3-frame
    product very unlikely; B->A 1000 B Resource never completed.
  - Switching to native link MTU 224 (Resource parts 143 B / 207 B packet)
    and later splitting every packet above 180 B made multi-part transfers
    complete reliably with retries (7-part 1.20 KB Resource for 1000 B random
    messages).
- **LXMF delivery paths observed**:
  - Content <= ~287 B: opportunistic encrypted single packet (packet raw
    above 224 B -> interface fragments; e.g. 16 B content is 2 fragments;
    250 B content is 3 fragments).
  - Content > ~287 B (300, 1000 B): LXMF falls back to a direct Link; 300 B
    random Resource was 496 B in 3 parts; 1000 B random Resource was 1.20 KB
    in 7 parts.

## 3. Bench/decoder adjustments found and kept

1. **HackRF TX callback semantics** (`hackrf_lib.py`): return 0 on the last
   data buffer and non-zero only on the next callback (like
   `hackrf_transfer`); returning non-zero immediately truncated long frames.
2. **Coherent IQ decimation** to 40 kHz (`afsk202.DECIM_TARGET = 40_000`):
   much better long-frame radio-TX decode than 20 kHz.
3. **FM audio limiter** (`afsk202.decode_audio_burst`): clip discriminator
   audio to +/-2.0 before matched filtering. On a weak/noisy VHF signal the
   discriminator produces rare +/-Nyquist phase glitches (up to +/-6.6 with
   dev=3 kHz) that dominated the correlator; with clipping, 50/180/224 B
   radio-TX frames that previously decoded 0/3 decoded consistently.
4. **Serial pacing** in `UV5RInterface`: 48 bytes per 20 ms (was 192 B) to
   avoid overrunning the radio's 256-byte serial ring during escaped 180/224
   B frames.
5. **Interface flow-control locking** (`_tx_lock` RLock): RNS Resource calls
   `process_outgoing()` from multiple worker threads. Without serialization
   two packets could pass the `interface_ready` check together; the radio's
   KISS parser skips DATA while a frame is in flight (`s_air`), and the
   HackRF bridge's busy drop answered READY again, cascading drops. Final
   B:1000 UHF run had 0 `DROP reason=busy` frames and completed first try.
6. **Configurable READY watchdog** (`flow_control_timeout`, default 5 s):
   needed when a bridge adds TX turnaround delay; otherwise the interface
   unlocked early while the bridge was still busy.
7. **Adaptive HackRF TX guard** (`hackrf_tnc.py`): wait (bench `--tx-guard
   5.0`) only when the radio recently transmitted, before the next HackRF TX,
   not between consecutive HackRF fragments. The NRFB RX needs recovery after
   its own TX; without it the first HackRF frame after a radio frame (link
   proof, resource advertisement) was often missed.
8. **Fragment frame budget 180 B** (`FRAG_MAX_FRAME`): the app's KISS cap is
   224 B, but the NRFB decoder is unreliable on long air frames. Controlled
   `txloop` measurements (same radio/PC, UHF, 10 unique frames each) at one
   clean window: 50 B 8/10, 100 B 5/10, 150 B 4/5, 180 B 5/10, 213 B 0/5,
   224 B 0/5; VHF showed the same length cliff plus longer noise windows.
   180 B keeps frames in the reliable range and splits 224 B announces into
   180+62, 195 B adverts into 180+33, 207 B resource parts into 180+45.
9. **Radio RX minimum frame**: air frames <18 B (payload+FCS) are ignored by
   the app; fragment padding to 16 B payload avoids losing short tails.

## 4. Validation results

All PASS entries below are SidebandCore LXMF messages delivered complete with
`sha256(received) == sha256(sent)` unless stated. Times are from send call to
delivery event and include Reticulum/LXMF retries and link establishment.

### UHF 432.500 MHz (fragment budget 180 B; thread lock/watchdog added during the B:300/B:1000 runs)

| Direction | Size (B) | Path | Result | Time (s) | SHA-256 (received == sent) | Observed air frames during case |
|---|---:|---|---|---:|---|---|
| A (radio) -> B (HackRF) | 16 | opportunistic, 2 UVF1 fragments | PASS | 19.4 | `1a51635e...65e9393f` | RX 180x2,62,81 |
| A -> B | 250 | opportunistic, 3 UVF1 fragments | PASS | 32.0 | `b816eb18...6b6f221a` | RX 83,180x3,81,134 |
| B -> A | 16 | opportunistic, 2 UVF1 fragments | PASS (attempt 2) | 8.2 | `a76e4ec6...ee1d13e` | TX 180,81,62 |
| B -> A | 250 | opportunistic, 3 UVF1 fragments | PASS | 67.4 | `666983e0...fbbab1` | TX 180x8,134x4,83 |
| A -> B | 300 | Link 224 + Resource (496 B, 3 parts) | PASS (attempt 2) | 53.3 | `7cb27028...8152d8` | RX 180x3,139,45x2,33,83x2,86 |
| B -> A | 300 | Link 224 + Resource (496 B, 3 parts) | PASS | 129.4 | `f8046528...744f26e3` | RX 180x3,62x3,118,115x3; TX 180x5,33,45x4,139x2,86x3,83x4 |
| A -> B | 1000 | Link 224 + Resource (1.20 KB, 7 parts) | PASS | 67.6 | `bbec2e83...69f4ff2c` | RX 180x9,45x6,91,49,62x2,86,83; TX 118,131,115 |
| B -> A | 1000 | Link 224 + Resource (1.20 KB, 7 parts) | PASS | 218.8 | `bbec2e83...69f4ff2c` | RX 180x2,62x2,118,131,115x5; TX 180x14,45x13,91,49,86x2,83x2 |

Notes:
- `RX` frames are radio TX -> HackRF RX (`RX_FRAME`); `TX` are HackRF TX ->
  radio RX (`TX_START`). Counts include Reticulum retries; fragment reassembly
  and link handshakes are transparent to LXMF/Sideband.
- An earlier 432.500 matrix (before the final 180 B fragment budget / limiter /
  tx-lock, using 224 B fragments) also delivered 64 B and 200 B both ways with
  matching SHA-256: A->B 64 B 52.0 s (`d08119e9...89ed27`), A->B 200 B 46.8 s
  (`e194479e...cd0c04`), B->A 64 B 6.6 s (`a21b8b23...6c1e3`), B->A 200 B
  49.6 s (`72feeb30...eea77e`), plus 16/250/300 B. The table above is the
  final-code result set.

### VHF 144.390 MHz

| Direction | Size (B) | Path | Result | Time (s) | SHA-256 (received == sent) | Observed air frames |
|---|---:|---|---|---:|---|---|
| A (radio) -> B (HackRF) | 300 | Link 224 + Resource (496 B, 3 parts) | PASS (final code) | 184.1 | `f8046528...744f26e3` | RX 180x5,62x2,83x3,86x2,33,45x3,139; TX 180x2,62x2,118x2,115x10 |
| B (HackRF) -> A (radio) | 1000 | Link 224 + Resource (1.20 KB, 7 parts) | PASS, SHA-256 matched (`65e539b7...f2d03cb6`) | ~125 (earlier run) | matches sent | Resource 7 parts; link MTU 224; completed with retries before final 180 B/limiter/lock tuning |

VHF notes:
- The VHF A->B 300 B final run needed 10 HackRF-TX transmissions of B's 115 B
  part requests (radio RX misses/retries) for 3 Resource parts; the link was established on the second
  link request. Final code uses the FM limiter, 180 B fragment budget, tx lock
  and 12 s READY watchdog.
- The NRFB VHF path is much noisier than UHF: idle RSSI was -70..-87 dBm on
  several 2m channels vs -101/-120 dBm on 432.500 after the noise window. VHF
  bad windows can last minutes; long frames depend on retries.
- A later final-code VHF B->A 1000 B single attempt failed at the link
  request: the radio missed B's 86 B link request (A log had no incoming link
  request; B's LXMF budget expired in 64.2 s). The earlier VHF B->A 1000 B
  PASS above used the same interface/link path (before the final 180 B/limiter
  tuning) and matched SHA-256; this is the documented NRFB VHF RX
  intermittency, not a fragmentation/link-MTU change.
- Before the FM limiter fix, weak VHF radio-TX bursts produced +/-6.6
  discriminator glitches and decoded 0/3 even for 50 B frames; after clipping
  they decoded consistently.

VHF caveats:
- The NRFB RX front end in this unit is markedly noisier on VHF (RSSI around
  -80 dBm even idle) than UHF (-120 dBm after switching back), and decoder
  bad windows can last minutes. The same interface/modem works, but message
  latency and retry counts are much higher than UHF.
- Before the FM audio limiter fix, weak VHF radio-TX bursts produced severe
  discriminator spikes and decoded 0/3 even for 50 B frames; after clipping
  they decoded consistently. VHF validation should be run with the limiter
  enabled (it is in `afsk202.py`; it does not alter the radio app or upper
  layers).

## 5. Known limitations (do not hide in a PR)

- **Radio RX on NRFB is intermittent** (`FSKRX` experimental in the firmware
  and in the app's own decoder history): frames are lost in bursts; Reticulum
  Resource/LXMF retries and multiple message attempts are required. On
  VHF/UHF, large 1000 B transfers completed after tens to hundreds of seconds
  with retries.
- **Long air frames (>~200 B) are much less reliable** than short ones on
  this unit. `FRAG_MAX_FRAME = 180` is an interface-level mitigation; raw
  224 B frames from a standard peer without this interface can still be
  missed by the radio.
- **Half-duplex radio recovery**: the radio's RX can miss the first HackRF TX
  frame immediately after its own transmission; the bench bridge therefore
  uses an adaptive 5 s turnaround guard and the host config uses
  `flow_control_timeout = 12`. On real radio-to-radio links both ends are
  radios and CSMA/turnaround is handled by the app/firmware; this guard is a
  bench/HackRF consideration, not required for `UV5RInterface` defaults.
- **Reticulum link establishment is single-shot per attempt**; if the link
  request or proof is lost, LXMF fails that message after its attempt budget
  (~65 s in these tests) and a new message/link attempt is needed. This is
  normal Reticulum behavior on a lossy link.
- **Frames shorter than 18 B payload+FCS are ignored** by the app RX path
  (`AX25_MIN_FRAME`); interface fragment tails are padded to 16 B payload.
- Frames from the radio's own TX at 144.390/432.500 are not tested against
  real third-party TNCs here; the peer was the HackRF Bell 202 bridge. The
  radio app remains transparent to Reticulum packets; no AX.25 address
  parsing is done by the app (raw payload framing only).
- `announce_cap = 100` and `flow_control_timeout = 12` in the bench configs
  are **bench-only** tuning; stock defaults are 2% and 5 s.

## 6. Security / encryption and operator responsibility

Reticulum encrypts end-to-end **by design**:

- SINGLE-destination packets and LXMF messages use X25519 key exchange with
  AES-256 tokens (with HMAC) and Ed25519 signatures; announces are signed but
  not encrypted.
- The UV-5R RNS TNC app and `UV5RInterface` are transparent KISS modems: they
  do not encrypt/decrypt user traffic and provide **no plaintext switch**.
- Any deployment is the operator's responsibility and must comply with local
  radio regulations (licensing, identification, permitted frequencies/modes,
  and encryption rules where applicable).

## 7. Reproducing the bench (commands used)

The development workspace contains the HackRF KISS bridge and unit tests
(`validation/hackrf_peer/`); the key commands were:

```sh
# modem/bridge unit tests (no hardware)
python3 -m unittest discover -s validation/hackrf_peer/tests -v

# host-interface basic checks
python3 validation/uv5r_iface_simtest.py

# radio TX -> HackRF RX and HackRF TX -> radio RX (set radio VFO to freq first)
python3 validation/hackrf_peer/bench.py radio-tx --freq 432500000 \
    --rx-lna 16 --rx-vga 16 --payload hex:<hex>
python3 validation/hackrf_peer/bench.py hackrf-tx --freq 432500000 \
    --rx-lna 16 --rx-vga 16 --tx-gain 8 --payload hex:<hex> --attempts 3

# HackRF KISS bridge used by node B (UHF example; VHF uses 144390000,
# tx-gain 24, rx-lna 16, rx-vga 16)
python3 validation/hackrf_peer/hackrf_tnc.py --port 5006 --freq 432500000 \
    --rx-lna 16 --rx-vga 16 --tx-gain 8 --tx-guard 5.0
```

Node A uses the radio's `/dev/ttyUSB0`; node B uses
`socket://127.0.0.1:5006`. The `SidebandCore` driver (`sb_lxmf_node.py`) and
matrix runner (`test_matrix.py`) in the development workspace send unique
random-content messages, wait for the receiver's SHA-256, and record observed
air frames. Radio VFO was changed with the serial monitor (`!set put 21
<MHz>` after leaving the app, then MENU -> APPS -> RNS TNC), with the app
reopened at the target frequency.

## 8. BLE host link validation (same RF bench)

The same two-node bench was repeated with the radio in **BLE** mode
(`RNS TNC` title shows `BLE OK`, app's `4` toggle selects BLE instead of
CABLE); node A used `port = socket://127.0.0.1:5005` through `ble_bridge.py`
(`bleak`, Nordic UART Service, ATT MTU 23 = 20-byte notifications), node B
still used the HackRF KISS bridge on `:5006`. Radio VFO 144.390 and 432.500
were tested; 433.500 was used as an extra UHF check.

### Host KISS path (single 50 B frames, HackRF peer)

| Path | VHF 144.390 | UHF 432.500 | UHF 433.500 |
|---|---:|---:|---:|
| Radio <- BLE (host sends KISS frame over BLE, radio transmits RF, HackRF decodes) | **10/10** | **10/10** | **5/5** |
| Radio -> BLE (HackRF transmits RF, radio receives and sends KISS DATA over BLE) | **8/20 (40%)** | **0/20 (0%)** | **1/20 (5%)** |
| Control: cable mode radio RX, same UHF 432.500 | (not compared) | **7/10 (70%)** | — |

`ble_bridge.py` connected to the paired radio (`CF:B0:3F:6E:C9:7C`, name
`EPIC HARE 89`) and forwarded KISS commands/READY/data in both directions.
**BLE host->radio TX is reliable; radio RF reception in BLE mode is severely
degraded**, much more on UHF than VHF, even though the same HackRF frames
decode at 70% with the cable.

### SidebandCore LXMF over BLE

- UHF 432.500: one **A (radio via BLE) -> B (HackRF) 16 B** SidebandCore
  message was delivered complete with matching SHA-256
  (`1a51635e...65e9393f`, 8.1 s) while the radio was in `BLE OK`; the message
  used the same 2-fragment interface packet and BLE path. Further discovery/
  message attempts were unreliable because B's 224 B announce fragments
  (180 + 62) are received in BLE mode with low probability and the second
  fragment can be lost while the radio is blocked sending the first frame's
  BLE notifications.
- A full BLE SidebandCore matrix could not be completed reliably with the
  current app build: discovery requires receiving B's 180+62 announce pair
  (or A's announces at B), which fails often at UHF; with `fragment_gap =
  1.0` on the HackRF side the gap avoids overlapping the radio's BLE output
  but does not fix the RF reception loss itself.

### Why BLE reception differs (measured + code analysis)

1. **Blocking BLE output in the app** (`rns_tnc.c` `kiss_send()` calls
   `BT_Send()` directly from `tick()`): the firmware's `BT_Send()` splits the
   KISS frame into 20-byte GATT notifications and waits for controller
   credits/connection events in a loop (up to 2 s). A 180 B receive frame
   becomes ~10 notifications; at the 30-50 ms slow BLE connection interval
   that is 300-500 ms inside one app tick. The app's `raw_stream()` keeps only
   the last `FSKRX_RAW = 32` FIFO words; measured word rate is ~157 words/s,
   so the raw buffer holds only ~204 ms. The next RF fragment (e.g. the 62 B
   second half of a 180+62 announce) arrives during that block and is lost.
   This explains the observed "first fragment decoded, second always missing"
   pattern and why `fragment_gap` helps timing but not the RF path.
2. **BLE radio coexistence / interference**: in BLE mode the same cable-mode
   RF path drops from 7/10 to 0/20 at 432.500 and 1/20 at 433.500, while VHF
   is 8/20. The BLE controller starts its own radio clocks (`CLK_CON1`,
   VDC13 1.40 V, 24 MHz/48 MHz PLL) as stock does and connection events occur
   every 30-50 ms (15 ms during "fast" transfers). 24 MHz x 18 = 432 MHz,
   so BLE clock/controller bursts are a plausible UHF desense/spur mechanism;
   the firmware also runs BLE from the main loop (`BTLE_Tick`), and
   `rate()` switches to 15 ms when data flows. This needs a firmware-side
   test (longer connection interval/lower BLE power) to confirm.
3. **Cable mode does not have the blocking output path**: serial writes are
   one short paced write per 48 B/20 ms in `UV5RInterface`, so the radio's
   `tick` keeps draining `FSKRX_Raw` and frames decode much better.

### Workarounds / mitigations tried on the host side

- `fragment_gap = 1.0` (new `UV5RInterface` config option): pauses between
  fragments of one upper-layer packet after READY so a BLE peer has time to
  drain its KISS output before the next fragment arrives. This is a timing
  workaround for the blocking `BT_Send`; it does not recover frames lost to
  BLE/RF coexistence.
- `fragment_frame` (new config option, default 180) lets a bench choose a
  smaller/larger air-frame budget (e.g. 224 to avoid fragmentation where the
  link fits, or smaller for BLE); 180 remains the recommended default for
  this radio's RX reliability.
- Use cable for RX-heavy traffic until the app BLE output/interference
  issues are fixed; BLE is currently reliable for host->radio control/TX.

## 9. Reception improvement research and timing measurements

### Sources checked

- **Open-UV5R-Mini issue #164 (KD8IAY)**: stock FSKRX mode 0 failed most
  packets (~2/110) because the chip never matched the AX.25 preamble with
  the TA1JS 1x sync, `REG_72` free-runs the bit clock after sync (random
  sample phase), and the 250 B window often ended mid-frame. Fix in the app:
  `REG_72 = 24778` (2 samples/bit, 2400 Hz), `REG_5D` bits 7-5 = 7 (~2042 B,
  6.8 s window), sync `0xFFFC`, dual sample-phase NRZI/HDLC/FCS decoder,
  early window restart only when quiet (no carrier 300 ms and no flag pair
  1 s), no screen redraw while flags arrive; FX.25 RS repair improves
  direwolf senders to 8-9/10. Remaining errors are the BK4819 demodulator
  itself (fast 1200/2200 alternation, lopsided deviation, overload).
- **Issue #164 comments**: 0x4829 NRFB users report duplicate/stale FIFO
  words from the firmware tail drain (`TAIL_WORDS=8` reading an empty FIFO);
  not proven inside real frames, but a firmware tail-drain/FIFO fix is
  suggested. Issues #159, #150 report the same symptom; PR #103's FFSK
  1200/2400 profile decoded only 1/10 in KD8IAY's comparison; PR #175 puts
  mode 2 (2x long-window dual-phase) into the firmware driver.
- **Open-UV5R-Mini docs BLUETOOTH.md**: BLE serial uses Nordic UART Service,
  ATT MTU 23 (20 B notifications); connection interval 30-50 ms, 15 ms when
  data is flowing; `BT_Send` waits for controller credits (up to 2 s); the
  controller runs its own HCI event loop from `APP_Tick`; BLE start uses
  stock's clocks/VDC13; BLE radio is 2.4 GHz only.
- **Open-UV5R-Mini docs RE-NOTES / RX-WIRE**: TX/RX switching settling is
  about 11 ms; BK4819 receive audio does not reach the MCU (the FSK engine or
  a hardware receive-audio wire is needed).
- **TA1JS / uv-k5-aprs / armel APRS RX**: same BK4819 FSK engine; UV-K5
  APRS uses hardware FFSK 1200/1800 TX (non-Bell-202) and raw FIFO software
  decode; useful as a reference for register setup, not as a drop-in for
  Bell 202 TX.

### Preamble / channel-open to data-start measurement

HackRF TX -> radio RX in cable mode at 432.500, 50 B frames, 8 trials per
KISS TXDELAY setting (HackRF preamble flags approximate):

| KISS TXDELAY (10 ms units) | preamble | decoded |
|---:|---:|---:|
| 5 | ~8 flags / 50 ms | 6/8 |
| 10 | ~15 flags / 100 ms | 6/8 |
| 15 | ~23 flags / 150 ms | 5/8 |
| 20 | ~30 flags / 200 ms | 2/8 |
| 30 | ~45 flags / 300 ms (default) | 6/8 |
| 60 | ~90 flags / 600 ms | 5/8 |
| 100 | ~150 flags / 1000 ms | 6/8 |

The chip with the app's 2x/0xFFFC setup already syncs with ~8 preamble flags;
longer preambles do not change the ~50-75% per-frame success ceiling. Keep
the default `txdelay = 300 ms` (45 flags): it is safe for third-party TNCs
and costs little; no mandatory extra delay between channel keying and data
start was found beyond normal preamble flags.

### Radio TX -> RX turnaround measurement

Radio transmits a 50 B frame (cable KISS), then HackRF sends a 50 B frame
after delay D; 2 trials per delay at 432.500:

| D after radio READY | decoded |
|---:|---:|
| 0 s | 1/2 |
| 0.25 s | 1/2 |
| 0.5 s | 0/2 |
| 1 s | 2/2 |
| 2 s | 1/2 |
| 3 s | 1/2 |
| 4 s | 1/2 |
| 5 s | 1/2 |
| 6 s | 2/2 |

No systematic dead time is required in cable mode: D=0 can decode and the
overall ~50% loss is the NRFB FSKRX intermittency, not a fixed switch delay.
The earlier bench 5 s adaptive `tx_guard` was therefore a conservative
half-duplex collision aid, not a measured radio requirement; `flow_control_timeout
= 12` is only needed when such a guard is used.

### Code suggestions (for app/firmware, not flashed here)

1. **App BLE output ring (applied in `rns_tnc.c`)**: `kiss_send()`/`kiss_ready()`
   now queue into a 512 B `s_btout` ring (worst-case escaped 224 B frame is
   451 B, plus 4 B READY = 455 B of the 511 B usable). Each tick drains at
   most one 20-byte notification with `BT_Send()`, after `raw_stream()`, so
   `FSKRX_Raw`/`FSKRX_Poll` keep running between notifications and the next RF
   fragment is not lost to BLE output blocking. Frames are queued whole or
   dropped whole (no partial frame in the KISS stream, `WFAIL` counted), the
   ring is cleared on disconnect, and wrap-around is split at the ring end.
   App RAM is 1349 B (data+bss) of 1536 B. `BT_SendStart()` is not in
   `src/module/modules.def`, so a truly non-blocking send needs a firmware
   API export; one 20-byte `BT_Send()` chunk is the shortest wait the export
   allows (it can still wait for one credit if the controller is full).
   Verified by host C test `validation/ble_ring_host.py` (gcc against the
   firmware headers/stubs); hardware BLE RX re-bench is pending, and the
   BLE/UHF coexistence loss in section 8 is separate from this blocking path.
2. **Firmware BLE coexistence (still open)**: add an app/firmware option to use a slower
   BLE connection interval (e.g. 70-100 ms instead of 30-50/15 ms) while a
   radio RX app uses the serial link, and/or lower BLE TX power while
   receiving; test with `btmon`/connection update on the radio. Also avoid
   the `rate()` switch to 15 ms for KISS traffic if it worsens RX. This
   directly tests the 24 MHz-spur/UHF coexistence hypothesis seen above
   (0/20 UHF vs 8/20 VHF in BLE mode).
3. **Firmware FSKRX tail drain**: investigate `TAIL_WORDS=8` stale FIFO
   words reported in #164; if they enter the raw stream inside a frame,
   fix the FIFO/tail handling in `src/radio/fskrx.c` (PR #175 already
   proposes mode 2 2x/long-window; the app carries the same decoder).
4. **Keep native interface choices**: 180 B fragment budget, 224 B link MTU,
   dual-phase app decoder, no redraw within 1.5 s of flags, quiet-only window
   restart. Do not increase frames above 180 B for this NRFB unit.
5. **Host-side**: keep `fragment_gap` for BLE/slow peers, use cable for
   RX-heavy tests, and use `fragment_frame` only for controlled bench
   comparisons; standard Reticulum/Sideband compatibility is unchanged.
   The app output ring is included in `rns_tnc.c`; after a radio BLE re-bench
   with a build that has the ring, update section 8's table if the RX
   retention improves (the measured 0/20 UHF, 8/20 VHF numbers predate it).
