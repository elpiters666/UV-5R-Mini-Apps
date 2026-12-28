# APRS app: BLE GPS options and frequency templates

Fork branch `aprs-dev` of `elpiters666/UV-5R-Mini-Apps` (upstream `MegaTheLEGEND/UV-5R-Mini-Apps`), app `aprs/` (APRS 1.7). Delivery: work on the fork, PR later. Test runner: host `gcc -std=c11 -O1 -Wall -Wno-attributes -Wno-unknown-pragmas -c aprs/aprs.c -I tests -I tests/stubs -I src` against the firmware checkout (`/tmp/opencode/open-uv5r`), plus `python tests/aprs_host.py` and `python tests/extra_host.py` where applicable.

## Specs

- **S1**: "una opcion en la configuracion de la APP ARPS para encender o apagar BLE" — APRS settings row `BLE` with ON/OFF. OFF stops the Nordic UART serial link (BT_Init(0)) and ignores incoming position lines; ON restores it. Default ON.
- **S2**: "formato para recibir la posicion $GPS o NMEA" — APRS settings row `FORMAT` with `$GPS` / `NMEA`. `$GPS` accepts only `$GPS,lat,lon`; `NMEA` accepts only `$GPRMC` / `$GPGGA` lines with a valid fix. Default `$GPS`.
- **S3**: "actualizar la posicion en la configuracion de la APP APRS en la Radio con la ultima obtenida (si se selecciona la opcion)" — APRS settings row `SAVE POS` with YES/NO. YES copies each accepted BLE fix into the LAT/LON settings (`s_c.lat/lon`, persisted on leave like the other settings); NO keeps the static LAT/LON. Default NO. The settings screen shows the latest BLE position below the rows ("y la posicion abajo").
- **S4**: "Cargar tambien las frecuencias de APRS de los principales paises (o regiones) con sus ISO 3166-1 tanto en VHF, como en UHF si existen como templates para su seleccion (no te olvides de argentina, chile, peru bolivia y brasil, uruguay, paraguay)" — the `REGION` row cycles through country/region templates labelled with ISO 3166-1 alpha-2 codes: VHF channels for at least US, CA, MX, AR, BO, BR, CL, CO, PE, PY, UY, GB, DE, FR, ES, IT, NL, PL, RU, ZA, JP, CN, KR, TH, AU, NZ, plus UHF where a channel exists: AR 430.930 (ENACOM), EU 432.500, JP 431.040, AU 439.100, NZ 432.575. Selecting a template sets FREQ and remembers the template index (REGION_KEY) so repeated frequencies stay distinct.
- **S5 (correction, L3)**: AR VHF is 144.390 MHz (primary national band plan, AFSK 1200 baud, FM) and AR UHF AX.25 is 430.930 MHz (ENACOM band plan).
- **S6 (privacy, L4)**: "NO pasar informacion de ubicacion de las pruebas al GITHUB (mantener eso privado!!!! IMPORTANTE)" — no test location, coordinates, device identifiers or capture data go into repository files, commits or GitHub.

## Tasks

- T1 (S1-S3) settings rows, persistence in the app store, BLE/format/save-pos behaviour — inline.
- T2 (S4) ISO-coded VHF/UHF region table and `miles()` US check — inline.
- T3 docs/version (manifest 1.8, README, app help) — inline.

## Log

- L1 (2026-12-27, user): "Tambien actualizar la posicion en la configuracion de la APP APRS en la Radio con la ultima obtenida (si se selecciona la opcion). Antes que esto, deberia haber una opcion en la configuracion de la APP ARPS para encender o apagar BLE, formato para recibir la posicion $GPS o NMEA, y la primera que te dije si actualiza la posicion en la configuracion y la posicion abajo. Cargar tambien las frecuencias de APRS de los principales paises (o regiones) con sus ISO 3166-1 tanto en VHF, como en UHF si existen como templates para su seleccion (no te olvides de argentina, chile, peru bolivia y brasil, uruguay, paraguay). como venis con la automatizacion?"
- L2 sources for S4: aprs.world 2026 frequency table (VHF per country), Wikipedia APRS frequencies (UHF 432.5 EU, 430.5125 NL phased out, ISS), aprsisce wikidot frequency list (AU 439.100, NZ 432.575), JARL/gist (JP 431.040). PE and BO have no listed channel: Region 2 default 144.390 assumed (marked in code comment).
- L3 (2026-12-27, user): "correccion para AR: \"\nVHF (2m) - Estándar\t144.390 MHz\tFrecuencia prioritaria en el plan de bandas nacional (AFSK 1200 baudios, FM).\n\" \"\nUHF (70cm) - AX.25\t430.930 MHz\tFrecuencia prioritaria para APRS convencional en UHF según el plan de bandas de ENACOM.\n\"\n\nNO pasar informacion de ubicacion de las pruebas al GITHUB (mantener eso privado!!!! IMPORTANTE)"
- L4: AR entry corrected to AR 144.390 (VHF) + AR 430.930 (UHF); privacy rule kept: no test coordinates or device data in repo or GitHub, nothing pushed.
