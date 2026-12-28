# HackRF APRS bench transmitter/receiver

`aprs_hackrf.py` is the Python Bell 202 (1200/2200 Hz) AX.25/APRS modem used for
the bench tests. It drives `hackrf_transfer`, so a HackRF/PortaPack switched to
HackRF mode (`hackrf` shell command on Mayhem) appears as a normal HackRF One.

Requires `numpy`, `scipy` and `hackrf_transfer` in `PATH`.

```sh
# status packet on 144.390 MHz
python3 aprs_hackrf.py tx N0CALL 2 APRS 0 WIDE1-1,WIDE2-1 ">BENCH STATUS"

# APRS message to a radio (9-character addressee field, message number {1)
python3 aprs_hackrf.py msg N0CALL 2 N0CALL-1 "HELLO BENCH" --seq 1

# acknowledge the radio's message number 01
python3 aprs_hackrf.py ack N0CALL 3 N0CALL-1 01

# receive and decode APRS frames for 2 seconds
python3 aprs_hackrf.py rx 2.0
```

Notes from the bench:

- The radio's BK4819 FSK path synchronized reliably with the HackRF TX
  deviation at about 5–8 kHz and moderate TX gain (the script defaults are
  8 kHz and gain 15). 2 kHz deviation was not decoded. In the APRS background
  runs a 60-flag preamble worked reliably and a 30-flag preamble missed; the
  inbox/message tests used 120 flags. Some first-attempt frames were not
  decoded on the bench (BLE ON and OFF alike); resending the identical frame
  was received and ACKed.
- The radio receiver window stays busy for several seconds after a sync; the
  APRS app now re-arms immediately after decoding a valid frame.
- The script prints decoded TNC2-style lines and the raw AX.25 bytes. No
  station locations or device identifiers are embedded in the script.
