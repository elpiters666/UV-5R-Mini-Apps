# APRS app

This page documents the APRS app for Open-UV5R-Mini (module `APRS`, id `6`),
the current version **1.42** and the historical changes that lead to it. It
covers receive/background operation, individual messages and ACKs, the bounded
inbox (general bulletins, announcements, configured group bulletins and
alerts/emergencies), settings, BLE GPS, APRS format conformance, the HackRF
bench and tests.

## Contents

- [Current status (APRS 1.42)](#current-status-aprs-142)
- [Version history](#version-history)
- [Fork development and MegaTheLEGEND releases](#fork-development-and-megatthelegend-releases)
- [Settings and keys](#settings-and-keys)
- [Receive path](#receive-path)
- [Background mode](#background-mode)
- [Individual messages, ACKs and retries](#individual-messages-acks-and-retries)
- [Inbox: general bulletins, announcements and group bulletins](#inbox-general-bulletins-announcements-and-group-bulletins)
  - [Bulletin, announcement and group-bulletin examples and screens](#bulletin-announcement-and-group-bulletin-examples-and-screens)
- [Alert and emergency](#alert-and-emergency)
- [Inbox storage and clearing](#inbox-storage-and-clearing)
- [BLE GPS and Android configuration](#ble-gps-and-android-configuration)
- [APRS format conformance](#aprs-format-conformance)
- [APRS symbol names](#aprs-symbol-names)
- [HackRF bench and host tests](#hackrf-bench-and-host-tests)
- [APRS data type screenshots](#aprs-data-type-screenshots)
- [Dual-watch A/B feasibility](#dual-watch-ab-feasibility)
- [Task-bar notifications](#task-bar-notifications)
- [Firmware PRs and verification](#firmware-prs-and-verification)
- [Privacy and placeholders](#privacy-and-placeholders)

## Current status (APRS 1.42)

Latest app build: **28,600 bytes**, module version `0x12A` (1.42), installed
on the UV-5R Mini with firmware **v1.0.28**. Live test passed after fixing a
glyph-index overflow found during the install (T-Z); region table, rendering,
settings and legacy state migration verified on the radio. Host parser tests pass. The fast text renderer draws
a whole line in one LCD window (one `ST7735S_SetWindow`/`ST7735S_End` per line),
folds each character once, has no per-pixel division and fills the blank 8th
glyph row in one `ST7735S_FillRect`; the 5x7 glyph table (320 bytes) is copied
from the app image to scratch RAM at start. Settings row scrolling no longer
redraws the title (only after FREQ/REGION changes); targeted row redraw
completes all requested rows in one tick (up to 9) and full content redraw
advances up to 3 rows per tick. Station distances/bearings are cached per
station until our position or miles setting changes; symbol and region tables
are packed without pointer arrays; the inbox record uses 48-byte text and a
tight scratch layout (with legacy-record migration), saving 924 bytes of app
image vs 1.40. Reception decoding is unchanged: the BLE/GPS link and drawing
gate are held off only for a real carrier, TX, or a confirmed preamble/frame
(several flag pairs within 150 ms); isolated noise flag pairs do not cycle the
BLE controller or freeze the screen.

What works in the current version:

- Receive on the APRS app foreground or as the main-screen `MODULATION = APRS`
  background mode: positions (plain/compressed/Mic-E), status, objects, items,
  weather, telemetry, third-party, ACK/REJ and `:` messages; station list with
  distance/bearing or age; APRS symbol names in words.
- Individual messages addressed to our call sign: numbered messages are
  acknowledged and repeated until ACK/REJ or timeout; reply-ACK `{MM}AA` is
  copied exactly into the ACK, `AA` marks our outstanding outgoing message as
  received, and duplicate copies are deduped on `MM` ignoring `AA`.
- Bounded inbox of 16 entries (newest first), kept across background/foreground,
  app update and reboot in one checksummed app-storage record:
  - individual messages addressed to our call sign;
  - every received alert/emergency (Mic-E Emergency, Alternate/overlay `\!`
    Emergency symbol, or `!ALERT!`/`!EMERGENCY!` text), regardless of addressee;
  - general bulletins (`BLN` + digit + five spaces) as `BLNn`;
  - general announcements (`BLN` + uppercase letter + five spaces) as `ANNx`;
  - group bulletins (`BLN` + digit + five-character group name) only when the
    group name matches `LISTEN GROUP 1:` or `LISTEN GROUP 2:`, labelled with
    the configured group name (`BRIG1`, `BMMD1`, ...).
- `*` deletes the selected inbox entry; same-origin bulletin/announcement lines
  replace the existing line; there is no time-based expiry (APRS 1.2 chapter
  14: messages held until killed, bulletins/announcements cleared by the user;
  valid retransmissions reappear).
- Only individual messages addressed to our call sign are ACKed. General
  bulletins, announcements, group bulletins, unmatched groups, `ALL`, `QST`,
  `CQ` and NWS (`NWS-xxxxx`) are never ACKed. A bare message addressed to a
  group name is an ordinary message and is not put in the inbox.
- Settings `BLN NOTIF` and `ANN NOTIF` default ON; configuring a listening group
  name implies notifications for its group bulletins are ON; an all-space group
  row shows `-----` and disables that group.
- BLE GPS updates (`$GPS,lat,lon` or NMEA) with quiet gating, position guard on
  beacons, WIDE FM/FM setup at start, and the alert/emergency beacon keys with
  confirmation. 1.40 only counts a confirmed preamble/frame (several flag pairs
  in 150 ms), carrier or TX as busy, so the BLE controller stays stable on an
  idle/noisy channel instead of restarting on every noise flag pair.
- **Key responsiveness (1.34–1.41)**: the screen redraw is split into small
  pieces (one row or line per APRS tick; a full clear is 2 bands, then the
  title, then rows); list/message/settings selection and text edits redraw only
  the changed rows (targeted step mask), with a full content redraw fallback
  when keys arrive faster than the redraw. The full-line text renderer uses one
  LCD window per line; 1.37 copies the 5x7 glyph table to scratch RAM at start.
  1.38 removes the title redraw from settings scrolling; 1.39 completes all
  targeted rows in one tick (up to 9) and advances a full content redraw up to 3
  rows per tick; 1.40 filters the activity check so isolated noise flag pairs no
  longer toggle the BLE link or hold the redraw, while real carrier/TX/confirmed
  preamble/frame still protect the 32-word FSK raw FIFO; 1.41 removes per-pixel
  division/folding from `text_line`, fills the 8th row with one FillRect, caches
  station distance/bearing, packs symbol/region tables, shrinks inbox text to
  48 bytes and tightens the scratch layout (with legacy state migration). The foreground
  state/flash save waits for 1 s without keys and no active drawing; the
  background scratch record keeps its checksum.

## Version history

The app manifest gives the current release; earlier rows come from the app's
changelog/history documented in this repository. **Current** is the version
documented as working in this README.

| Version | State | Main changes | Evidence |
|---|---|---|---|
| **1.42** | **Current** | Compact region table: all IARU regions (`R1/R2/R3` VHF, `R1 UHF`) + only countries with a channel different from their region (BR, PY, UY, JP, CN, KR, TH, AU, NZ, AR UHF); old saved region indices normalize by frequency; build 28,600 bytes (−116 vs 1.41) | Host tests + build; live radio test pending |
| 1.41 | Superseded | Space/speed pass: `text_line` without per-pixel division/fold + FillRect 8th row; cached APRS_Distance; packed symbol/region tables; inbox text 48 bytes, tighter scratch layout with legacy state migration; build 28,716 bytes (−924 vs 1.40) | Host tests + build; radio bench pending |
| 1.40 | Superseded | Activity guard counts only a confirmed preamble/frame (multiple flag pairs in 150 ms), carrier or TX; isolated noise flag pairs no longer cycle BLE start/stop or block redraw; reception decoding unchanged | Host tests + radio idle/frame bench |
| 1.39 | Superseded | Targeted row redraw completes all requested rows in one tick (up to 9); full content redraw advances up to 3 rows per tick; settings scroll title fix from 1.38; RX gate unchanged | Host tests + radio screen |
| 1.38 | Superseded | Settings scroll no longer redraws the title (only after FREQ/REGION edits) and targeted row redraw draws 3 rows per tick; RX drawing gate unchanged/restored | Host tests + radio screen |
| 1.37 | Superseded | Glyph table copied to scratch RAM at start (drawing reads RAM, no flash access for text); its row-redraw-during-RX experiment was reverted in 1.38 | Host tests + radio screen |
| 1.36 | Superseded | Fast full-line text renderer (one LCD window per line, const 5x7 font in flash, no extra RAM); 1 s idle before foreground flash save | Host tests + radio screen/bench |
| 1.35 | Superseded | Incremental row/line redraw for list/message/settings selection and text edits (with full content fallback when keys outpace the redraw), 2-band full clear; keeps the 1.34 deferred flash save | Host tests + radio key-navigation bench |
| 1.34 | Superseded | Chunked screen redraw (one row/line per tick; full clear spread over 8 bands plus title) and foreground flash save deferred until 300 ms without keys and while drawing; background scratch checksum preserved | Host tests + radio key-navigation bench |
| 1.33 | Superseded | Configured group-bulletin entries show the configured group name (`BRIG1`, `BMMD1`) in the inbox, read header and notification; old `GBLNn` labels migrate cleanly on load | Host tests + radio bench |
| 1.32 | Superseded | Group bulletins labelled with the configured group name instead of `GBLNn`; old `GBLNn` entries migrated on load | Radio bench |
| 1.31 | Superseded | Settings rows renamed `LISTEN GROUP 1:` and `LISTEN GROUP 2:` (fits 21 columns as `LISTEN GROUP 1: BRIG1`) | Radio bench (settings) |
| 1.30 | Superseded | Only standard `BLNnNAME` group bulletins matching a configured listening group enter the inbox; bare group-message `GRP1`/`GRP2` handling removed and old entries discarded | Host tests + radio bench |
| 1.29 | Superseded | Typed 16-entry inbox (individual, alerts/emergencies, general bulletins/announcements, group bulletins), reply-ACK `AA`/dedupe, single `STATE_KEY` flash record, `*` delete, replacement, BLN/ANN notification settings, `LISTEN GROUP` configuration | Host tests + radio bench |
| 1.28 | Superseded | App parser keeps the full reply-ACK message number `MM}AA` for exact `ackMM}AA` | Radio bench with firmware 1.0.28 |
| 1.27 | Superseded | Alert/emergency beacons and setting ask for confirmation before transmitting | Implemented/documented |
| 1.26 | Superseded | Keys `3`/`4` send one-shot alert/emergency beacons; `ALERT` setting for automatic beacons; `\!` emergency symbol | Implemented/documented |
| 1.25 | Superseded | Pending inbox across background/foreground, message retries, position guard, alert/emergency comment, BLE quiet gating, APRS symbol names in words | Radio bench (documented) |
| 1.24 | Superseded | Background `MODULATION = APRS` receive without debug monitor; receiver re-arms after a decoded frame; two `Dx_t` streams in scratch | Radio bench (documented) |
| 1.22 | Superseded | WIDE FM/FM check at start, `0xFFFC` sync, deferred redraw during reception | Documented |
| 1.16 | Superseded | App's own 1200/2200 sampler decoder with FIFO draining | Documented |
| 1.11 | Superseded | Yellow `Callsign:` line with a space after the colon | Documented |
| 1.10 | Superseded | Callsign line above position and age | Documented |
| 1.9 | Superseded | Blue position and age line | Documented |
| 1.8 | Superseded | BLE on/off, `$GPS`/NMEA format, SAVE POS, ISO 3166-1 APRS frequency templates | Documented |

## Fork development and MegaTheLEGEND releases

The fork's `main` keeps rapid internal build numbers (1.40 is the current
verified build) for bench work. The MegaTheLEGEND apps repository uses public
release versions; the internal iterations since its last release are squashed
into the next release when a PR is opened. The mapping is:

| Fork internal versions | MegaTheLEGEND release | Status |
|---|---|---|
| 1.9 and 1.28–1.40 | APRS 1.9 | Merged upstream via PR [#85](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/pull/85); maintainer added `system: 1.0.26` (first system with a record over 256 bytes) |
| 1.41–1.42 | APRS 1.10 | Local space/speed and compact region-table pass pending the next upstream PR |
| 1.24–1.27 | APRS 1.8 | Merged upstream via PR #79 |
| 1.8 | APRS 1.8 | Base release |

Workflow for every upstream release (the `upstream` remote points at
`MegaTheLEGEND/UV-5R-Mini-Apps`):

1. `git fetch upstream` and create the PR branch from the current upstream main
   (`git switch -c pr/aprs-<version> upstream/main`, or use a separate worktree).
2. Copy the verified APRS files from fork `main` (`aprs/aprs.c`,
   `aprs/aprs_inbox.h`, `aprs/aprs_pkt.c`, plus tests/images if updated) and
   update `aprs/README.md`, `aprs/manifest.json`, the root README APRS row and
   the APRS sub-READMEs to the upstream release version. Do not copy fork-only
   `odd/` files or the fork internal version table into the upstream tree.
3. In `aprs/README.md` follow the existing upstream convention: state
   "This page documents APRS <version> (the fork's internal <ranges> iterations
   are squashed into this version)" and reference only the upstream release
   version in feature sections and bench rows.
4. Set `aprs/manifest.json` `version` to the next MegaTheLEGEND version and
   compact `news` to that release; keep `description` under 600 characters and
   `sources` with the `USER_APP` file first.
5. Run the host tests and build with the firmware's Node builder, commit on
   `pr/aprs-<version>`, push to `origin` (the fork) and open the PR against
   `MegaTheLEGEND/UV-5R-Mini-Apps:main`. Never push directly to `upstream`.
6. After merge, update the mapping table/status here; the next fork internal
   build starts from `main` and the next PR uses the next upstream version.

## Settings and keys

Settings are opened with `*` from the APRS station list and scroll in an
eight-row window (`MENU PICK`, `UP/DOWN` change, `EXIT DONE`):

| Row | Values / default | Meaning |
|---|---|---|
| `FREQ` | frequency or `AUTO` | APRS frequency; `AUTO` uses the region template |
| `REGION` | `AUTO <region>`, all IARU regions (`R1/R2/R3` VHF, `R1 UHF`) or a country exception | APRS frequency template |
| `CALL`, `SSID` | call sign, 0-15 | Source call sign (stored in the radio APRS config) |
| `ICON` | `PERSON`, `CAR`, `HOUSE`, `BIKE`, `TRUCK`, `RV`, `BOAT`, `JEEP` | Position symbol |
| `LAT`, `LON` | DDMM.mm and DDDMM.mm | Static position; `*` flips N/S or E/W |
| `BEACON` | `OFF`, `10 MIN`, `20 MIN`, `30 MIN` | Timed beacon while the app/mode runs |
| `RX MODE` | `1200/2200`, `1200/2400` | Bell 202 or FFSK receive mode |
| `BLE` | `ON` / `OFF` (default `ON`) | Advertise BLE serial GPS link |
| `FORMAT` | `$GPS` / `NMEA` | Accepted BLE GPS line format |
| `SAVEPOS` | `NO` / `YES` | A BLE fix updates `LAT`/`LON` |
| `ALERT` | `OFF` / `ALERT` / `EMERGENCY` | Automatic beacon alert/emergency mode |
| `BLN NOTIF` | `ON` / `OFF` (default `ON`) | Notification on general bulletins |
| `ANN NOTIF` | `ON` / `OFF` (default `ON`) | Notification on general announcements |
| `LISTEN GROUP 1:` | 5 characters, spaces padded; default `-----` | Group name for standard group bulletins; configured implies notification ON |
| `LISTEN GROUP 2:` | 5 characters, spaces padded; default `-----` | Second group name; configured implies notification ON |

Station-list keys: `UP/DOWN` pick, `MENU` details, `1` beacon, `2` messages,
`3` alert beacon, `4` emergency beacon, `*` settings, `0` RX mode, `EXIT` leave.

Messages view keys: `UP/DOWN` pick, `MENU` edit/send/read/reply (reply only for
individual messages), `*` delete the selected inbox entry, `EXIT` back. Read
view: `MENU` reply (individual only), `UP/DOWN` previous/next entry, `*`
delete, `EXIT` back.

## Receive path

The app uses the BK4819 FSK modem as a 2400 samples/s sampler (two samples per
1200 baud bit), the same approach as TNC BLE / RNS TNC:

- `REG_72 = 24778` (2400 Hz sample clock), `REG_5D |= 0x00E0` (long capture
  window), sync word `0xFFFC` (the flags as they look at 2 samples/bit).
- Both sample streams are decoded in the app (NRZI, flags, bit stuffing, FCS).
  The app allocates only two `Dx_t` streams in scratch RAM (676 bytes).
- The FSK FIFO is polled as RNS TNC does; redraws and the BLE/GPS link are
  paused while the carrier is on, while transmitting, or while a confirmed
  preamble/frame is being decoded (several flag pairs within 150 ms), so the
  FIFO does not overflow during a frame. Isolated noise flag pairs are ignored
  so they do not freeze the screen or cycle the BLE controller.
- After a valid frame is decoded the receiver is re-armed immediately
  (`rx_rearm`) instead of waiting for the 5 s capture window to expire, so
  messages and acknowledgements can follow one another.
- The long window is restarted only in a quiet moment, matching RNS TNC.
- Bandwidth/modulation are forced and checked only when the app starts
  (APRS 1.22): `narrow = false`, `wfm = false`, modulation FM,
  `RADIO_Apply()` and verification of `REG_43 == 0x3028` (WIDE FM filter),
  with a fallback write if the radio changed it. There is no periodic re-check
  while running.

Background mode uses the same receiver code in `vm_tick()` (no screen
drawing). It does not write flash: settings are read at start, GPS fixes stay
in RAM, and background updates stay in scratch until the foreground tick
flushes the state record.

## Background mode

The APRS app is also a main-screen mode (`#define APP_MODE 1`). It is defined
by selecting **APRS** in `MODULATION` on a side; when the main screen is active
the app starts in the background on that side's **VFO frequency**. There is no
separate frequency stored for the mode: change the side's VFO (or the APRS
app's `FREQ`/`REGION` before leaving it) to choose the channel.

- Call sign, SSID, latitude, longitude, icon and beacon period come from the
  radio's APRS configuration (`APRSCONF`, the same 10 bytes the APRS app
  edits).
- `BLE`, `FORMAT`, `SAVE POS`, notification toggles and listening group names
  come from the app's own `STATE_KEY` record loaded at start.
- The app sets WIDE FM/FM at start, arms the receiver, and `leave()` calls
  `APP_Background(vm_tick)`. It stays resident while the main screen is shown.
- The mode stops when another app opens, the side/mode/frequency changes, a
  scan or transmission needs the receiver, or dual watch starts; it is started
  again after at most 3 s when conditions allow.
- Received individual messages, enabled bulletins/announcements/group bulletins
  and every alert/emergency call `APP_Notify()`: screen wake, green LED blink
  and the envelope icon in the top bar until the app is opened; the main-screen
  bottom line shows `MSG FROM <call>`, `BLN3 FROM <call>`, `BRIG1 FROM <call>`,
  `EMERG FROM <call>`, etc. for 8 s. Disabled types are stored in the inbox
  without waking or beeping; other stations/status/positions use the bottom
  line (`<call> <KIND>`/distance).
- Verified on radio with 1.24–1.33 (see the bench table). A debug build with
  `DEBUGGING=1` must not be used for background tests: the diagnostic monitor's
  `SCRATCH_Get()` call ends the background app on the first sync. Release
  builds do not force `DEBUGGING`.

## Individual messages, ACKs and retries

APRS 1.2 chapter 14 individual message format:

- `:` + 9-character space-padded addressee + `:` + text (up to 40 in the UI,
  standard 67) + optional `{NN` (two digits in the UI; 1-5 alphanumeric
  characters per standard). UI allowed characters exclude `{`;
  `AX25_ParseCall` validates the message addressee when sending.
- Messages without `{id}` are stored but not ACKed. Messages addressed to our
  call sign and carrying `{id}` are ACKed; only the addressee acknowledges.
- **ACK**: `:<sender> :ack<message-number>` copies the received message number
  exactly (1-5 characters) without appending a message identifier; `rej` is
  recognised and shown, but the app does not generate `rej`.
- **Reply-ACK `{MM}AA`** (APRS 1.2 chapter 14, New Message Number Format):
  - incoming `:{...}{MM}AA` is ACKed as `ackMM}AA` (exact copy);
  - `AA` is matched against our outstanding outgoing message number; a match
    marks it `IT WAS RECEIVED`;
  - dedupe compares only the `MM` part after `{`, ignoring `AA`, so a copy with
    another `AA` does not add a second inbox entry;
  - outgoing messages keep the app's short `{NN}` format.
- **Retries**: unacknowledged messages repeat with the same message number
  immediately, after 30 s, every 60 s through the first 5 minutes, then every
  5 minutes until about one hour (de-facto APRS schedule). The status line
  shows `SENT, NO ANSWER YET`, `IT WAS RECEIVED`, `IT WAS REFUSED` or
  `DELIVERY FAILED` (with a beep on failure). Retries wait while the channel is
  busy (`RADIO_Carrier`), stop after ACK/REJ or when the user edits the message,
  and run while the APRS app is open in the foreground.
- **Position guard**: `send_beacon()` uses the live BLE fix or static
  `LAT`/`LON`; with neither or `0,0` it refuses with `NO POSITION SET` and
  never transmits `0000.00N/00000.00W`. Applies to automatic and manual
  beacons and alert/emergency beacons.

## Inbox: general bulletins, announcements and group bulletins

The inbox is bounded to **16 entries**, newest first. It holds individual
messages addressed to our call sign, every received alert/emergency, general
bulletins, general announcements and configured group bulletins. The oldest
entry is evicted only when the 16-entry capacity overflows; `*` deletes the
selected entry in the message list or read view.

Classification against APRS 1.2 chapter 14 and ACK rules:

- **Individual message to our call sign**: stored as `MSG ME` with sender and
  text, always notified, ACKed/retried as described above. Reply-ACK `{MM}AA`
  handling and dedupe on `MM` apply.
- **General bulletin**: `:BLNn     :text` (single digit `n` + five spaces) is
  stored as `BLN` with ID `n` (`BLN3`, `BLN8`, ...). Stored unconditionally;
  notification follows `BLN NOTIF` (default ON). Not ACKed.
- **General announcement**: `:BLNx     :text` (single uppercase letter `x` +
  five spaces) is stored as `ANN` with ID `x` (`ANNQ`, `ANNR`, ...). Stored
  unconditionally; notification follows `ANN NOTIF` (default ON). Not ACKed.
- **Group bulletin**: `:BLNnNAME:text` is the standard APRS 1.2 group-bulletin
  format: `n` is one digit, `NAME` is up to 5 characters padded with spaces to
  five, making the 9-character addressee `BLN` + digit + 5 group characters.
  It is adopted only when those five group characters equal `LISTEN GROUP 1:`
  or `LISTEN GROUP 2:`; otherwise it is not put in the inbox and not notified.
  A matching group bulletin is stored, read and notified under the configured
  group name (`BRIG1`, `BMMD1`, ...), not `GBLNn`; configuring a listening
  group implies its notification ON. Not ACKed.
- **Non-standard group messages removed**: a bare `:GROUP    :text` addressee
  is an ordinary APRS message, not a group bulletin. Version 1.30 removed the
  1.29 `GRP1`/`GRP2` handling and discards those old inbox entries on load.
- **Alerts and emergencies**: any received packet with Mic-E Emergency
  position comment (destination A/B/C bits 0/0/0), Alternate/overlay `\!`
  Emergency symbol, or a free-text comment/status/message/bulletin starting with
  the proposed `!ALERT!`/`!EMERGENCY!` prefix is stored in the inbox and
  notified regardless of addressee or notification settings. It is ACKed only
  if it is also an individual message to our call sign with a message ID.
- **Other/NWS**: NWS messages (`NWS-xxxxx`) and the obsolete no-`:` bulletin
  format are not adopted as inbox bulletins; `ALL`, `QST`, `CQ` and group
  addressees are never ACKed. Other packet types are classified for the station
  list.
- **Replacement**: a later bulletin/announcement with the same origin and ID
  (and same configured group for a group bulletin) replaces the stored text and
  marks it unread; retransmitted identical text does not duplicate it.
- **Clearing/expiry**: no time expiry is defined by APRS 1.2 chapter 14;
  messages remain until killed and bulletins/announcements are cleared by the
  user (valid retransmissions reappear). The app uses the 16-entry bound plus
  `*` delete.
- **Notifications and labels**: enabled notifications show the main-screen note
  (`BLN3 FROM ...`, `ANNR FROM ...`, `BRIG1 FROM ...`, `EMERG FROM ...`), wake
  the screen with the envelope and beep; disabled types are still stored in the
  inbox without waking or beeping. `APP_Notify()` uses the one core envelope
  icon; distinct per-type icons are not in the apps API.

### Bulletin, announcement and group-bulletin examples and screens

The captures below are 3x nearest-neighbour copies of the radio's 128x128 LCD
content from bench tests with fictitious Papua New Guinea `P2DEMO` stations and
English text; the top bar is cropped and the configured radio call sign,
coordinates and any sensitive data are not shown.

| What | Received information field / TNC2 | Inbox label |
|---|---|---|
| Group bulletin, `BRIG1` = `LISTEN GROUP 1:` | `P2DEMO-4>APZUV5,WIDE1-1,WIDE2-1::BLN5BRIG1:FICTIONAL GROUP BULLETIN` | `P2DEMO-4 BRIG1 ...` (no ACK) |
| Group bulletin, `BMMD1` = `LISTEN GROUP 2:` | `P2DEMO-5>APZUV5,WIDE1-1,WIDE2-1::BLN6BMMD1:FICTIONAL COMMAND BULLETIN` | `P2DEMO-5 BMMD1 ...` (no ACK) |
| General bulletin | `P2DEMO-2>APZUV5,WIDE1-1,WIDE2-1::BLN8     :FICTIONAL GENERAL BULLETIN` | `P2DEMO-2 BLN8 ...` (no ACK) |
| General announcement | `P2DEMO-3>APZUV5,WIDE1-1,WIDE2-1::BLNR     :FICTIONAL GENERAL ANNOUNCE` | `P2DEMO-3 ANNR ...` (no ACK) |
| Individual message to our call sign | `P2DEMO-6>APZUV5,WIDE1-1,WIDE2-1::<our-call> :FICTIONAL INDIVIDUAL TEST{55` | individual text; radio answered `ack55` |

| Screen | Capture |
|---|---|
| Inbox list: group labels `BMMD1`/`BRIG1`, announcement `ANNR` and individual message | [`images/inbox_list_types.png`](images/inbox_list_types.png) |
| Group bulletin for `BRIG1` (`LISTEN GROUP 1:`) | [`images/inbox_group_bulletin_brig1.png`](images/inbox_group_bulletin_brig1.png) |
| Group bulletin for `BMMD1` (`LISTEN GROUP 2:`) | [`images/inbox_group_bulletin_bmmd1.png`](images/inbox_group_bulletin_bmmd1.png) |
| General bulletin `BLN8` | [`images/inbox_general_bulletin.png`](images/inbox_general_bulletin.png) |
| General announcement `ANNR` | [`images/inbox_general_announcement.png`](images/inbox_general_announcement.png) |
| Individual message read view | [`images/inbox_individual.png`](images/inbox_individual.png) |

## Alert and emergency

APRS has no separate emergency message Data Type. The formal APRS 1.2 markers
are the Mic-E Emergency position comment (destination A/B/C bits 0/0/0) and
Alternate Table `\!` Emergency symbol (`APRS-Symbols.pdf`); the free-field
comment/status/message prefix `!EMERGENCY!` or `!ALERT!` is the proposed
WB4APR emergency-code convention. Received detection covers all of them (see
the inbox section) and always notifies/stores the packet, even when not
addressed to our call sign.

Sending is controlled by the `ALERT` setting (`OFF`, `ALERT`, `EMERGENCY`) and
the station-list keys:

- `1` - normal beacon (uses `ALERT` if set);
- `3` - **ALERT beacon**: comment starts with `!ALERT!`;
- `4` - **EMERGENCY beacon**: comment starts with `!EMERGENCY!` and symbol is
  `\!` (Alternate Table Emergency).

The position guard applies (`NO POSITION SET` without a live/static position).
Keys 3/4 are one-shot and do not change the saved `ALERT` setting, so automatic
beacons keep the chosen mode. Every alert/emergency beacon and selecting
`ALERT`/`EMERGENCY` in settings asks for confirmation on an `APRS ALERT`
screen (`MENU SEND` / `EXIT CANCEL`), stating what comment/symbol is sent and
"ONLY FOR REAL DANGER!" for emergency; cancel restores the previous setting.
Automatic beacons use the already-confirmed `ALERT` setting so background
operation works without a prompt. `ALERT` is kept in the app state record
(bits 3-4).

## Inbox storage and clearing

A frame received while the app runs as `MODULATION = APRS` must survive the
background-to-app hand-over: the core clears shared app RAM on
`MODULES_Open()` and the storage API refuses writes from a background tick.
The whole bounded inbox (16 `Msg_t` entries, newest first), app options and
the two listening group names live in one checksummed `State_t` at offset 1024
of the scratch RAM already used by the receive decoder (`STATE_SCRATCH_OFF`,
after the two `Dx_t` streams). The record is rewritten whenever the inbox, read
state, options or group names change.

When the app runs in the foreground it saves that record as one key
(`STATE_KEY`) in the app's own external-flash sector record; background mode
only updates scratch and the foreground tick flushes it (the storage API keeps
its no-background-write rule). The foreground CRC is computed once at flush
time (not on every state touch) and 1.36 waits until 1 s without keys and no
active screen drawing before starting a flash save, so the erase/program does
not swallow key presses. On opening the app, a valid scratch record is newest
and is flushed to flash; otherwise the flash record is restored and the newest
unread entry opens directly. Old `OPT_KEY`/`FREQ_KEY`/`REGION_KEY`
values are read once for migration when no state record exists yet. The old
two-message `PEND_KEY` layout is superseded. Because `APP_Save` keeps one
newest keyed record, the earlier practice of saving several different keys is
replaced by the single state record. On load, old `GRP1`/`GRP2` entries are
discarded and group-bulletin labels are rebuilt from the configured group
name.

## BLE GPS and Android configuration

While the APRS app is open or in `MODULATION = APRS`, the firmware BLE serial
link is advertised (Nordic UART Service) unless `BLE` is OFF. A paired phone
writes `$GPS,<lat>,<lon>` (signed decimal degrees) or an NMEA
`$GPRMC`/`$GPGGA` line with a fix and disconnects; `FORMAT` chooses which is
accepted. The fix stays in RAM (1/100 minute), is used for beacons and
distances, and with `SAVE POS` ON also updates `LAT`/`LON`; otherwise those
stay the static default. `gps_poll()` stops the link (`BT_Init(0)`) while the
radio transmits, while a carrier is present, or while a confirmed
preamble/frame is active (several flag pairs within 150 ms); after the last
activity it keeps the link off for the 3 s `BLE_GUARD_MS` guard and restarts
it only after continuous quiet. Isolated noise flag pairs are not reception and
do not cycle the BLE controller. `tx_frame`
also stops the link at the start and end of every transmission. The radio's
own `BLUETOOTH` setting should stay OFF (as in the Android setup) so the core
monitor does not advertise beside the app; if it is ON the core monitor can
keep advertising (see [gps_ble/README.md](gps_ble/README.md)).

Android background GPS setup: see [android/README.md](android/README.md) and the
sanitized MacroDroid export [android/APRS_GPS_BLE.macro](android/APRS_GPS_BLE.macro).
The working stack is MacroDroid + BLE Tasker Plugin
(`nl.steinov.bletaskerplugin`), with the radio APRS app's `BLE` option **ON**;
no Shizuku is needed. The macro sends the phone fix as `$GPS,lat,lon` over the
Nordic UART Service every five minutes, even with the phone locked in the
background. The exported macro has the radio's BLE address replaced by
`AA:BB:CC:DD:EE:FF`; replace it after import. No coordinates, device addresses
or personal data are included.

## APRS format conformance

Checked against the APRS Protocol Reference 1.2 (`APRS12c`, the current
compilation linked by How APRS Works; APRS101 is obsolete) and *Understanding
APRS Packets*:

- **Position report / beacon**: `APRS/POSITION` uses `=` (position without
  timestamp, APRS messaging) + `ddmm.hhN` + symbol table + `dddmm.hhW` +
  symbol code + comment `Open-UV5R-Mini` (chapter 8; fixed 8/9-character
  lat/long, comment <= 43 characters). Destination `APZUV5` is an allowed
  experimental `APZxxx` software identifier (chapter 4); `WIDE1-1,WIDE2-1` is
  the typical digipeater path. Valid primary symbols `[ > - b k R Y j` are used
  for the eight configured icons.
- **User messages**: `:` + 9-character space-padded addressee + `:` + text
  (up to 40 in the UI, standard 67) + `{NN`. The UI's allowed characters
  exclude `{`; `AX25_ParseCall` validates the addressee (chapter 14).
- **Acknowledgements**: `:ADDRESSEE:ackNN` copies the received message number
  (1-5 characters) without appending a message identifier; `rej` is recognised
  but not generated (chapter 14).
- **Reply-ACK `{MM}AA`**: the firmware parser stopped at `}` and lost `AA`, so
  the app would answer `ackMM` instead of the required exact `ackMM}AA`. A
  firmware PR fixes the parser and adds regression checks:
  https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/266 (branch
  `elpiters666:fix/aprs-reply-ack-seq`). Firmware 1.0.28 merged this; outgoing
  messages remain the short `{NN}` format and the app can ACK incoming
  `{MM}AA` messages exactly.
- **Bulletins, announcements and group bulletins**: received and stored in the
  inbox as described above: general `:BLNn     :`, announcements
  `:BLNx     :` and configured group bulletins `:BLNnNAME:`; unmatched groups,
  NWS and bare group messages are not adopted. Bulletins/announcements are
  never ACKed. Obsolete no-`:` formats are treated as Status.
- **Not generated by this app**: status (`>`), objects/items (`;`, `)`),
  weather (`_`), telemetry (`T`), queries (`?`), third-party (`}`) and
  user-defined (`{`). APRS 1.33 receives/stores general bulletins and
  announcements and configured group bulletins; other types are classified for
  the station list only.

## APRS symbol names

No bitmap symbols are stored. `APRS_SymbolName()` in `aprs_pkt.c` contains the
two 94-entry APRS symbol name tables from `APRS-Symbols.pdf` (Primary `/` and
Alternate `\`, with overlays `0-9`/`A-Z`/compressed `a-j` mapped per the
specification). The station detail screen shows the documented name in words
(for example `ICON EMERGENCY` or `ICON CAR 3`) instead of raw code characters;
unknown/empty entries fall back to the raw two-character code. The table is
read-only (`const`) with no RAM cost; the APRS module is about 27 KB (well
below the 48 KB big slot).

## HackRF bench and host tests

The PortaPack was switched from Mayhem to HackRF mode with the Mayhem shell
command `hackrf` (USB PID becomes HackRF One `1d50:6089`). The bench script is
[`bench/aprs_hackrf.py`](bench/aprs_hackrf.py) (Bell 202 AFSK, AX.25 UI frame
builder, CRC-16/X.25, bit stuffing, NRZI, FM IQ through `hackrf_transfer`, and
an FM demodulator + AFSK/HDLC decoder for receive).

Current/latest bench results (all frames use fictitious `P2DEMO`/`N0CALL`
placeholders; no alert/emergency frames were transmitted in the bench tests):

| Version | Test | Result |
|---|---|---|
| 1.42 | Region table compacted | Build 28,600 bytes ver 0x12A (crc 2707D222) installed via serial on radio 1.40→1.42; host tests pass; region/exception table 270 vs 480 bytes (−210), net app −116 bytes; text renderer T-Z glyph overflow found and fixed before final install; legacy state preserved BLE/SAVE POS/ALERT/BLN/ANN/groups/LAT/LON; old REGION AR 144.390 normalized to R2 144.390; R1/R3 preview and cancel verified; radio left on 144.390/R2 |
| 1.41 | Space/speed pass | Host parser tests (incl. packed symbol tables) pass; Node build 28,716 bytes ver 0x129 crc EF4FF2F3 (−924 bytes vs 1.40); no radio bench yet (serial cable disconnected); legacy STATE_KEY migration added |
| 1.40 | BLE stable / noise flag filter | Build 29,640 bytes ver 0x128 (crc 7CB1DACA) installed; host tests pass; 60 s idle with BLE ON produced no busy triggers/icon toggles; a real HackRF frame (preamble 120) decoded while the BLE link was on; rapid 15-key settings scroll rendered the correct rows with a steady BT icon |
| 1.40 | Message reception / ACK TX | Individual test messages `PRUEBA RX 61{61` ... `103{103` addressed to `<configured>` entered the inbox; HackRF decoded ACKs `<configured>>APZUV5,WIDE1-1,WIDE2-1::P2DEMO-2 :ack61` (also 62,63,71,72,81,83,84,92,93,101,103 and retries 102,104). A few first attempts were not decoded on the bench with BLE ON and OFF alike; resending the identical frame was received and ACKed. No alert/emergency frames sent. |
| 1.39 | Menu movement batching | Build 29,472 bytes ver 0x127 (crc 6C669793) installed; host tests pass; targeted rows completed in one tick (up to 9), full content 3 rows/tick; RX gate unchanged |
| 1.38 | Settings scroll / no-RX latency | Build 29,488 bytes ver 0x126 (crc FE3B2847) installed; host tests pass; settings scroll title redraw removed, partial redraw up to 3 rows/tick; RX gate left unchanged |
| 1.37 | RAM glyphs + RX rows | Build 29,372 bytes ver 0x125 (crc 21EEF4A2) installed; host tests pass; LCD capture verified; fast line renderer reads glyphs from scratch RAM and targeted rows can redraw while receiving |
| 1.36 | Fast line renderer | Build 29,336 bytes ver 0x124 (crc 558488A1) installed; host tests pass; screen renders through the fast 5x7 line renderer (verified by LCD capture); rapid settings navigation settles correctly |
| 1.35 | Key latency / row redraw | Build 28,812 bytes ver 0x123 (crc 98FD47D5) installed; host tests pass; rapid 15 `DOWN` key injections registered all 15 settings rows and the final screen settled without stale rows |
| 1.34 | Key responsiveness build | Build 28,132 bytes ver 0x122 (crc 78E4D646) installed; host tests pass; 15 `DOWN` key injections at 160 ms intervals all registered in APRS settings and the screen settled correctly |
| 1.33 | Group-bulletin labels | `P2DEMO-2>...::BLN9BRIG1:...` and `P2DEMO-3>...::BLN3BMMD1:...` entered the inbox/read header as `P2DEMO-2 BRIG1` / `P2DEMO-3 BMMD1`; old `GBLNn` entries migrated to the configured group names without leftover bytes |
| 1.32 | Group-bulletin label migration | Group bulletins stored with the configured group name; old `GBLNn` inbox entries migrated on load |
| 1.31 | Settings labels | Settings showed `LISTEN GROUP 1: BRIG1` / `LISTEN GROUP 2: BMMD1` within 21 columns |
| 1.30 | Standard group bulletins only | With `LISTEN GROUP 1:`/`2:` configured, `:BLN7BRIG1:...` entered the inbox as `BRIG1`; bare `:BRIG1    :...` did not; old `GRP1`/`GRP2` entries were discarded |
| 1.29 | Inbox types, groups and notifications | General bulletin `:BLN3     :...` and announcement `:BLNQ     :...` entered the inbox/notified; initial group configuration/bulletin behavior (corrected to standard-only in 1.30); unmatched groups not adopted; no ACK for bulletin/announcement/group |
| 1.29 | Reply-ACK AA and dedupe | Radio sent `TEST{01`; HackRF sent `:N0CALL-1 :REPLY RX{AB}01`; radio answered `ackAB}01` and changed to `IT WAS RECEIVED`; a second `{AB}02` answered `ackAB}02` without a second inbox entry |
| 1.29 | Delete and persistence | `*` deleted the selected entry; inbox, options and group names survived app update/reboot in one checksummed record |
| 1.28 | Reply-ACK exact number | HackRF sent `:N0CALL-1 :REPLY ACK{AB}07` into background mode; radio replied `ackAB}07` and showed `MSG FROM N0CALL-2`; firmware 1.0.28 + app parser fixed |
| 1.24–1.25 | Background and round trip | Background `MODULATION=APRS` on 144.390 with `APRS W L`; messages kept across background-to-app hand-over; auto-ACK captured; radio-sent `1234{01` captured and HackRF `:ack01` changed status to `IT WAS RECEIVED` |
| 1.24 | Background receive | Status/position/message frames received in foreground and background; list showed `N0CALL-*`, `MSG FROM` note, symbol names and station detail |

Bench parameters that worked: 144.390 MHz, 2.4 MS/s HackRF sample rate, TX
deviation about 8 kHz (5 kHz also worked) and TX gain about 10–15 dB. A
deviation of 2 kHz was not decoded. The receiver window stays busy for a few
seconds after a sync; the re-arm change removes that wait after successfully
decoded frames. In the 1.25+ background run a 30-flag preamble was not decoded;
60 flags (500 ms) worked reliably.

Host parser tests:

```sh
python3 aprs/tests/run.py /path/to/firmware/checkout
```

`aprs/tests/aprs_pkt_host.c` checks general bulletin/announcement
classification, group-bulletin fields, that a bare group addressee remains an
ordinary message, reply-ACK number handling, alert/emergency markers
(Mic-E Emergency, `\!`, `!ALERT!`/`!EMERGENCY!`) and the packed symbol-name
tables (primary, alternate, overlay, compressed overlay and out-of-range). The app is built with the
firmware's Node/WebAssembly builder against a clean Open-UV5R-Mini checkout.

## APRS data type screenshots

Frames were sent from the HackRF/PortaPack (HackRF mode) to the radio APRS app
(foreground, 144.800 MHz, 60-flag preamble, 8 kHz deviation, TX gain 15). All
callsigns are fictional Papua New Guinea (P2) stations `P2DEMO-2` to
`P2DEMO-8`; the position is the fictional PNG location `0630.00S/14530.00E`.
No alert or emergency frame was sent in that test. The screenshots are 3x
nearest-neighbour copies of the 128x128 radio LCD content; the top bar was
cropped and the radio's own callsign and the distance/bearing row were blacked
out for privacy. All callsigns and coordinates shown are placeholders.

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
`TELEM`, `MSG`), the symbol name in words for position reports (`ICON CAR`),
coordinates for the position report, and the received comment/text. The `list`
screenshot shows the six-entry `HEARD_N` limit; receiving a seventh station
drops the oldest row.

## Dual-watch A/B feasibility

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

A core firmware change in Open-UV5R-Mini would be required: allow dual-watch
time-slicing while a mode is resident, pause/resume the mode around side
retunes (re-arm FSK after each retune), expose the side/frequency change to the
app, and keep its scratch RAM reserved. That is outside this apps repo and is
documented here as a design prerequisite rather than implemented.

## Task-bar notifications

The core provides one notification icon: `UI_F_NEWS`, the envelope drawn in the
top bar by `APP_Notify()` while `s_news` points at the background app.
Current APRS uses it for received individual messages, enabled general
bulletins/announcements/group bulletins and every alert/emergency; opening the
app clears it. Disabled notification types are stored in the inbox without
waking or beeping.

The APRS app parses `POS`, `STATUS`, `OBJECT`, `ITEM`, `WX`, `TELEM`, `3RD PT`,
`MSG`/`MSG ME`, `ACK`, `REJ`, `MIC-E` and `OTHER`. Distinct
alert/object/weather icons, counts or priorities need a core API extension
(`ui/status.h` icon enum and `APP_Notify` kind/count arguments), which is not
in this apps-only change.

## Firmware PRs and verification

- Reply-ACK message number preservation:
  https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/266 — **merged** in
  upstream firmware **v1.0.28**. `src/radio/aprs.c` in 1.0.28 keeps the full
  1-5 character message number (including `MM}AA` / `MM}`), so the app's ACK
  copies it exactly; `tests/aprs_host.py` on 1.0.28 reports `PASS`. On-air
  verification with firmware 1.0.28 and app 1.28–1.33: radio answered
  `ackAB}07`/`ackAB}01` exactly, marked the outgoing message `IT WAS RECEIVED`,
  and deduped a second copy with another `AA`. A radio updated to 1.0.28 was
  confirmed with `!ping` (`v1.0.28-web-...`).
- Background mode on the other side (APRS on B while A is channel/VFO):
  https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/267 — still draft/RFC;
  1.0.28 still runs only `s_mode[s_active]` and pauses dual watch for a mode.

## Privacy and placeholders

Callsigns in this document (`N0CALL-1`, `N0CALL-2`, `N0CALL-3`, `N0CALL-4`,
`N0CALL-5`, `P2DEMO-2` ... `P2DEMO-9`) and group names in the bench examples
are generic/fictional placeholders; no real station is identified. Test
coordinates (`0630.00S/14530.00E`), device addresses (`AA:BB:CC:DD:EE:FF`) and
raw captures are placeholders or sanitized; no real callsign, personal
coordinates, device address or raw IQ capture is committed to this repository.
The screenshots crop the top bar and/or black out the radio's own call sign,
distance/bearing and any sensitive data.
