# Android background GPS bridge for the APRS app

The working background configuration is **MacroDroid** (macro engine) plus the
**BLE Tasker Plugin** (`nl.steinov.bletaskerplugin`) Locale actions. No Shizuku
or ADB is needed.

## Apps

- MacroDroid (Play Store: `com.arlosoft.macrodroid`) — macro scheduling and
  location/Bluetooth control.
- BLE Tasker Plugin (`nl.steinov.bletaskerplugin`) — Locale action plugin used
  by MacroDroid for the BLE connect/send/disconnect sequence.

Grant both apps Bluetooth/Nearby devices and Location permissions, and set
MacroDroid to **Unrestricted** battery usage so the macro runs with the screen
locked.

## Radio side

- Open **APRS** once and set **BLE = ON** in the app settings (`*` → `BLE`).
  The app advertises the Nordic UART Service (NUS) while open or while running
  as `MODULATION = APRS` on the main screen.
- Find the radio's BLE address with any BLE scanner while it is advertising.
- In the imported macro replace the placeholder address `AA:BB:CC:DD:EE:FF`
  with your radio's address.

## Macro

[`APRS_GPS_BLE.macro`](APRS_GPS_BLE.macro) is a sanitized MacroDroid export
(JSON; the test radio's address has been replaced by the placeholder above).

Every five minutes it:

1. turns Location and Bluetooth on;
2. forces a fresh location update and stores it in the global variable
   `aprs_gps` as `$GPS,lat,lon`;
3. runs the BLE Tasker Plugin actions **Connect → Wait 2 s → Send
   `{v=aprs_gps}` → Wait 0.5 s → Disconnect** against the radio's address;
4. turns Location and Bluetooth off again.

If the location update fails, the previously saved `aprs_gps` value is sent.
The phone sends only the current fix at runtime; the exported macro contains
no coordinates or personal data.

## Import

Copy the `.macro` file to the phone and open it with MacroDroid (or use
MacroDroid → Import). Configure the BLE device address in the Connect action,
enable the macro and test once with the macro's play button. The radio APRS
list should show its `CALLSIGN:` line and the blue position/age line update.
