# APRS pending message and BLE gating

Fork branch `aprs-dev` of `elpiters666/UV-5R-Mini-Apps` (upstream `MegaTheLEGEND/UV-5R-Mini-Apps`), app `aprs/` (APRS 1.25).
Delivery: work and documentation on the fork; no upstream PR. Test runner: host `gcc` checks against the firmware
checkout (`/tmp/opencode/open-uv5r`) and the site's Node/WebAssembly app build (`tests/userbuild.mjs`), plus radio
bench tests with HackRF and the serial monitor.

## Specs

- **S1**: "implementa ese guardado de mensaje pendiente de la app" — an APRS message received while the app runs as
  `MODULATION = APRS` must be visible when the app is opened, instead of disappearing when shared app RAM is cleared.
- **S2**: "Tambien verifica que cuando estas trabajando con la radio, recibiendo o emitiendo, el BLE quede bloqueado
  para no molestar en la performance de la recepcion o emision de radio, cuadno termina la portadora, esperar unos
  segundos y si esta activa ahi volver a esperar o emitir por BLE." — the APRS BLE GPS link is stopped while the
  radio transmits or receives a carrier/frame and stays off for a quiet guard time after the carrier ends; any new
  carrier/transmission restarts the wait before BLE is used again.
- **S3**: "Actualiza el repo propio con todo esto asi leo todo lo que documentaste en el github mio" — update the
  fork's English documentation (APRS page, Android setup and app notes), manifest/news and commit on `aprs-dev`;
  publish only to the user's fork for reading, never upstream or a PR.
- **S5**: "Pone un PR en el firmware con todo el detalle de justificacion" — firmware PR for the reply-ACK `{MM}AA` parser/ACK fix, with tests and rationale (PR #266 on MegaTheLEGEND/Open-UV5R-Mini).
- **S6**: "si no hay seteo de posicion o bien no se alimenta por BLE automaticamente, no permitir el envio de ubicacion en '0'" — refuse beacons when effective position is unset/0,0 (`NO POSITION SET`).
- **S7**: "implementa los reintentos, tal cual la documentacion" — repeat numbered user messages until ACK/REJ or timeout using the documented de-facto schedule; show delivery state/failed.
- **S8**: "No implementes los simbolos graficos (definilos por palabras y escribilo con el codigo correspondiente, segun documentacion)" — no bitmaps; map the 188 APRS symbol codes/overlays to the documented word names and show them in the station detail.
- **S9**: "Me interesa que el usuario pueda mandar un mensaje de alerta o emergencia, como se implementa en la documentacion" — `ALERT` setting OFF/ALERT/EMERGENCY; beacon comment begins `!ALERT!`/`!EMERGENCY!`, EMERGENCY uses `\!` symbol (APRS emergency-code convention).
- **S10**: "Recorda subir todo al repo de mi usuario de github!!!!" — commit and push `aprs-dev` to `elpiters666/UV-5R-Mini-Apps`; firmware branch pushed and PR opened.
- **S4 (privacy)**: keep test coordinates, device addresses, raw captures and personal data out of the repository
  and commits; the Android macro keeps the `AA:BB:CC:DD:EE:FF` placeholder.

## Tasks

- T1 (S1) pending-message bridge between background mode and foreground app; validate on radio — inline.
- T2 (S2) BLE activity gate around APRS receive/transmit with quiet guard; verify on radio — inline.
- T3 (S3, S4) docs, manifest/version, ODD log, commit and push to the fork — inline.
- T4 (S5) firmware parser/ACK fix, tests, fork branch and PR — done (PR #266).
- T5 (S6-S9) position guard, retries, alert/emergency and symbol word table — inline.
- T6 (S10) build/verify and push all app changes to the fork — inline.

## Log

- L1 (2026-12-27, user): "implementa ese guardado de mensaje pendiente de la app. Tambien verifica que cuando estas trabajando con la radio, recibiendo o emitiendo, el BLE quede bloqueado para no molestar en la performance de la recepcion o emision de radio, cuadno termina la portadora, esperar unos segundos y si esta activa ahi volver a esperar o emitir por BLE. Actualiza el repo propio con todo esto asi leo todo lo que documentaste en el github mio"
- L2 (2026-12-28, user): "2. Pone un PR en el firmware con todo el detalle de justificacion. 3. si no hay seteo de posicion o bien no se alimenta por BLE automaticamente, no permitir el envio de ubicacion en "0". 4. implementa los reintentos, tal cual la documentacion. No implementes los simbolos graficos (definilos por palabras y escribilo con el codigo correspondiente, segun documentacion). Me interesa que el usuario pueda mandar un mensaje de alerta o emergencia, como se implementa en la documentacion. Recorda subir todo al repo de mi usuario de github!!!!"
- Evidence: firmware `tests/aprs_host.py` passes (reply-ack now keeps `AB}07`, ack keeps `MM` prefix); app module builds at version 1.25, size 23,244 bytes (6 shelf sectors, under the 48 KB big slot); `APRS_BuildBeaconAlert` emits `!EMERGENCY!`/`!ALERT!` comments and `\!` for emergency; 188 symbol names map to words; pending message restored/auto-opened on radio earlier.
- L3 (2026-12-28, user): "podemos mergearla en el main de mi repo por favor. Respecto a la emergencia en APRS no hay un tipo de mensaje de alerta o emergencia? si es un beacon, seria bueno que tenga un numero o tecla espeacial para enviarlo con la ubicacion, como el beacon de locacion tiene el "1" que tenga uno especial para emergencia o alerta con la locacion. Me interesa tambien poner un PR en el repo de megathelegend del firmware, pidiendo que se habilite la posibilidad de tener app en background, por ejemplo APRS cuando tenes un canal de comunicacion "A" en channel o VFO y el "B" en Channel o VFO en modulacion "APRS" para que mantenga en background el beacon (si esta habilitado) o la recepcion de mensajes y alertas."
- L4: main fast-forwarded and pushed to origin (e6f3600); APRS 1.26 adds dedicated list keys 3 (!ALERT! beacon) and 4 (!EMERGENCY! beacon with \! symbol), ALERT setting remains for automatic beacons; firmware draft RFC PR #267 opened for running a background mode (APRS) on the other side while the active side is a channel/VFO with dual watch (https://github.com/MegaTheLEGEND/Open-UV5R-Mini/pull/267).
- L5 (2026-12-28, user): "podriamos agregar que ante un beacon de alerta o emergencia por tecla 3 o 4, o configuracion "ALERT", pida una reconfirmacion, indicando lo que implica mandar una alerta o un aviso de emergencia. Mergealo en el main de mi repo porfavor. Luego mandalo como PR al repo de APPs de megathelegend, ajustando el PR a la siguiente version de su repo."
- L6: APRS 1.27 adds the APRS ALERT confirmation screen for keys 3/4 and key 1 with ALERT active, and for choosing ALERT/EMERGENCY in settings (cancel restores the old value); automatic beacons use the confirmed setting. Rebuilt and installed on radio; main pushed.
- L7: confirmation screen verified on radio (`APRS ALERT`, `EMERGENCY BEACON`, `SENDS LOCATION WITH !EMERGENCY! COMMENT`, `ONLY FOR REAL DANGER!`, `MENU SEND EXIT CANCEL`). Fork main pushed (814066a). Upstream apps PR opened as APRS 1.8 on current upstream main (wire-check): https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/pull/79
- L8 (2026-12-28, user): "ajusta todo protegiendo la privacidad inclusive de los call sign de los demos, tanto en el repo propio, como en los PRs de megathelegend. Por Favor, revisa todo, para mantener la privacidad de los datos..." — sanitized callsigns/coordinates/MAC in docs, scripts and demos to generic N0CALL/placeholder values; PR branches and PR text updated; old branch history pruned of the same values where possible.
- L9: HackRF bench round-trip recorded in `aprs/README.md`: background message -> `MSG FROM` note, auto-ACK captured, pending message restored; radio message -> HackRF capture, HackRF ACK -> `IT WAS RECEIVED`; 60-flag preamble noted, privacy placeholders kept.
- L10: radio updated to firmware 1.0.28 (`!ping` confirmed `v1.0.28-web-...`); upstream PR #266 merged and 1.0.28 `tests/aprs_host.py` PASS; PR #267 still draft and A/B background not supported. Hardware reply-ACK bench blocked: HackRF/PortaPack not present on USB.
- L11: HackRF sent APRS position/status/object/item/positionless weather/telemetry/message frames to the radio with fictional PNG callsigns P2DEMO-2..8 and fictional PNG coordinates 0630.00S/14530.00E; captured radio LCD screenshots (redacted own callsign/distance, cropped top bar) added under aprs/images and described in aprs/README.md; no alert/emergency frames sent.
- L12: APRS app 1.28 parser keeps the full reply-ack message number {AB}07 so the ACK is ackAB}07; fixed in aprs_pkt.c, built and installed, verified on air with firmware 1.0.28 on 144.390 (background mode) showing MSG FROM N0CALL-2.

