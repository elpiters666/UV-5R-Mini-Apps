#!/usr/bin/env python3
"""APRS Bell-202 AX.25 TX/RX using a HackRF One (hackrf_transfer) for bench tests.

Usage:
  aprs_hackrf.py tx <src> <src_ssid> <dest> <dest_ssid> <path> <info> [--gain N]
  aprs_hackrf.py msg <src> <src_ssid> <to> <text> [--seq N]
  aprs_hackrf.py ack <src> <src_ssid> <to> <seq>
  aprs_hackrf.py rx <seconds> [--out file.iq]
  aprs_hackrf.py decode <file.iq>
"""
import sys, subprocess, os, time, tempfile
import numpy as np
from scipy.signal import resample_poly

FS = 2400000
FREQ = 144390000
SPB = FS // 1200  # 2000 samples per bit
F_MARK = 1200.0
F_SPACE = 2200.0
DEVIATION = 8000.0


def fcs16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return (~crc) & 0xFFFF


def addr_field(call: str, ssid: int, last: bool) -> bytes:
    call = call.upper().ljust(6)[:6]
    out = bytearray((ord(c) << 1) & 0xFF for c in call)
    out.append((0x60 | ((ssid & 0xF) << 1) | (1 if last else 0)) & 0xFF)
    return bytes(out)


def build_ax25(dest, dssid, src, ssid, path_list, info: bytes) -> bytes:
    out = bytearray()
    fields = [(dest, dssid, not path_list), (src, ssid, not path_list)]
    for i, (c, s) in enumerate(path_list):
        fields.append((c, s, i == len(path_list) - 1))
    for c, s, last in fields:
        out += addr_field(c, s, last)
    out += b"\x03\xf0" + info
    f = fcs16(bytes(out))
    out += bytes([f & 0xFF, f >> 8])
    return bytes(out)


def bytes_to_nrzi_levels(data: bytes, preamble_flags=30, tail_flags=2):
    """Return list of line levels (1 = mark 1200 Hz, 0 = space 2200 Hz) for the frame."""
    levels = []
    cur = 0
    ones = 0

    def put_bit(b):
        nonlocal cur, ones
        if b == 0:
            cur ^= 1
        levels.append(cur)
        if b:
            ones += 1
            if ones == 5:
                # stuffed zero (only for data; flags handled separately)
                cur ^= 1
                levels.append(cur)
                ones = 0
        else:
            ones = 0

    def put_flag():
        # 0x7E LSB first: 0,1,1,1,1,1,1,0, no stuffing
        nonlocal cur, ones
        for i in range(8):
            b = (0x7E >> i) & 1
            if b == 0:
                cur ^= 1
            levels.append(cur)
        ones = 0

    for _ in range(preamble_flags):
        put_flag()
    for byte in data:
        for i in range(8):
            put_bit((byte >> i) & 1)
    for _ in range(tail_flags):
        put_flag()
    return levels


def levels_to_audio(levels):
    """Continuous-phase Bell 202 AFSK audio, one bit = SPB samples at FS."""
    n = len(levels) * SPB
    audio = np.empty(n, dtype=np.float32)
    phase = 0.0
    idx = 0
    two_pi = 2.0 * np.pi
    inc_mark = two_pi * F_MARK / FS
    inc_space = two_pi * F_SPACE / FS
    t = np.arange(SPB, dtype=np.float64)
    for lv in levels:
        inc = inc_mark if lv else inc_space
        ph = phase + inc * t
        audio[idx:idx + SPB] = np.sin(ph)
        phase = (ph[-1] + inc) % two_pi
        idx += SPB
    return audio


def audio_to_iq(audio, dev=DEVIATION, amp=100, lead_ms=10, tail_ms=10):
    lead = int(FS * lead_ms / 1000)
    tail = int(FS * tail_ms / 1000)
    a = np.concatenate([np.zeros(lead, np.float32), audio, np.zeros(tail, np.float32)])
    phase = np.cumsum(2.0 * np.pi * dev * a / FS).astype(np.float32)
    iq = np.empty((len(a), 2), dtype=np.int8)
    iq[:, 0] = np.clip(np.rint(np.cos(phase) * amp), -127, 127).astype(np.int8)
    iq[:, 1] = np.clip(np.rint(np.sin(phase) * amp), -127, 127).astype(np.int8)
    return iq


def tx_bytes(data: bytes, gain=10, preamble=30, tail=2, dev=DEVIATION, amp=100, freq=FREQ):
    levels = bytes_to_nrzi_levels(data, preamble, tail)
    audio = levels_to_audio(levels)
    iq = audio_to_iq(audio, dev=dev, amp=amp)
    path = os.path.join(tempfile.gettempdir(), "aprs_tx.iq")
    iq.tofile(path)
    cmd = ["hackrf_transfer", "-t", path, "-f", str(freq), "-s", str(FS),
           "-a", "0", "-x", str(gain)]
    if freq != FREQ:
        cmd[cmd.index(str(freq))] = str(freq)
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return len(audio) / FS


def parse_path(s: str):
    out = []
    if not s:
        return out
    for item in s.split(","):
        item = item.strip()
        if not item:
            continue
        if "-" in item:
            c, ss = item.split("-", 1)
            out.append((c, int(ss)))
        else:
            out.append((item, 0))
    return out


def cmd_tx(args):
    src, ssrc, dst, sdst, path, info = args[:6]
    gain = 10
    if "--gain" in args:
        gain = int(args[args.index("--gain") + 1])
    frame = build_ax25(dst, int(sdst), src, int(ssrc), parse_path(path), info.encode("latin-1"))
    dur = tx_bytes(frame, gain=gain)
    print(f"TX {src}-{ssrc}>{dst}-{sdst} path={path} info={info!r} bytes={len(frame)} dur={dur:.3f}s")


def cmd_msg(args):
    src, ssrc, to, text = args[0], args[1], args[2], args[3]
    seq = 1
    if "--seq" in args:
        seq = int(args[args.index("--seq") + 1])
    # APRS message addressee field: 9 chars, space padded
    to9 = to.upper().ljust(9)[:9]
    info = f":{to9}:{text}" + (f"{{{seq}" if seq else "")
    frame = build_ax25("APRS", 0, src, int(ssrc), [("WIDE1", 1), ("WIDE2", 1)], info.encode("latin-1"))
    dur = tx_bytes(frame)
    print(f"TX MSG {src}-{ssrc}->{to}: {text!r} seq={seq} bytes={len(frame)} dur={dur:.3f}s")


def cmd_ack(args):
    src, ssrc, to, seq = args[0], args[1], args[2], args[3]
    to9 = to.upper().ljust(9)[:9]
    info = f":{to9}:ack{seq}"
    frame = build_ax25("APRS", 0, src, int(ssrc), [("WIDE1", 1), ("WIDE2", 1)], info.encode("latin-1"))
    dur = tx_bytes(frame)
    print(f"TX ACK {src}-{ssrc}->{to}: ack{seq} bytes={len(frame)} dur={dur:.3f}s")


def rx_capture(seconds, out=os.path.join(tempfile.gettempdir(), "aprs_rx.iq"), lna=16, vga=24, amp=0, freq=FREQ):
    nsamp = int(seconds * FS)
    cmd = ["hackrf_transfer", "-r", out, "-f", str(freq), "-s", str(FS),
           "-n", str(nsamp), "-a", str(amp), "-l", str(lna), "-g", str(vga)]
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def demod_frames(iq_path):
    raw = np.fromfile(iq_path, dtype=np.int8)
    if len(raw) < 4:
        return []
    iq = raw[0::2].astype(np.float32) + 1j * raw[1::2].astype(np.float32)
    # FM discriminator
    d = np.angle(iq[1:] * np.conj(iq[:-1]))
    # Resample 2.4M -> 48k (factor 1/50)
    audio = resample_poly(d, 1, 50).astype(np.float32)
    # remove DC and scale
    audio -= np.mean(audio)
    # Decode: try symbol phase offsets and both initial NRZI levels
    frames = []
    nbits = len(audio) // 40
    if nbits < 20:
        return []
    t = np.arange(40, dtype=np.float64)
    ref_mark = np.exp(-2j * np.pi * F_MARK * t / 48000.0)
    ref_space = np.exp(-2j * np.pi * F_SPACE * t / 48000.0)
    for off in range(40):
        if off + nbits * 40 > len(audio):
            nbits2 = (len(audio) - off) // 40
        else:
            nbits2 = nbits
        if nbits2 < 20:
            continue
        segs = audio[off:off + nbits2 * 40].reshape(nbits2, 40)
        cm = np.abs(segs @ ref_mark)
        cs = np.abs(segs @ ref_space)
        lv = (cm > cs).astype(np.uint8)
        # NRZI decode, both possible previous levels
        for prev0 in (0, 1):
            prev = prev0
            ones = 0
            buf = []
            in_frame = False
            for l in lv:
                bit = 1 if l == prev else 0
                prev = int(l)
                if bit:
                    ones += 1
                    if in_frame:
                        buf.append(1)
                    if ones >= 7:
                        in_frame = False
                        buf = []
                    continue
                if ones == 5:
                    ones = 0
                    continue
                if ones == 6:
                    # closing 0 of a flag: the 7 bits before it (leading 0 + six 1s) are not data
                    if in_frame and len(buf) >= 7 and ((len(buf) - 7) % 8) == 0:
                        fb = buf[:len(buf) - 7]
                        by = bytes(sum(fb[j + k] << k for k in range(8)) for j in range(0, len(fb), 8))
                        if len(by) >= 2 and fcs16(by[:-2]) == (by[-2] | (by[-1] << 8)):
                            if by not in frames:
                                frames.append(by)
                    in_frame = True
                    buf = []
                    ones = 0
                    continue
                ones = 0
                if in_frame:
                    buf.append(0)
    return frames


def ax25_text(frame: bytes) -> str:
    """TNC2-ish decode of dest, src, path, info."""
    addrs = []
    i = 0
    while i + 7 <= len(frame):
        call = "".join(chr(b >> 1) for b in frame[i:i + 6]).rstrip()
        ssid = (frame[i + 6] >> 1) & 0xF
        last = frame[i + 6] & 1
        addrs.append(f"{call}-{ssid}" if ssid else call)
        i += 7
        if last:
            break
    if i + 2 > len(frame):
        return ""
    ctrl = frame[i]; pid = frame[i + 1]
    info = frame[i + 2:-2]
    dst = addrs[0] if addrs else "?"
    src = addrs[1] if len(addrs) > 1 else "?"
    path = ",".join(addrs[2:])
    txt = info.decode("latin-1", "replace")
    return f"{src}>{dst}{',' + path if path else ''}:{txt}"


def cmd_rx(args):
    secs = float(args[0])
    out = os.path.join(tempfile.gettempdir(), "aprs_rx.iq")
    if "--out" in args:
        out = args[args.index("--out") + 1]
    rx_capture(secs, out)
    frames = demod_frames(out)
    print(f"RX {secs}s frames={len(frames)}")
    for f in frames:
        print("  ", ax25_text(f), "hex=" + f.hex())


def cmd_decode(args):
    frames = demod_frames(args[0])
    print(f"frames={len(frames)}")
    for f in frames:
        print("  ", ax25_text(f), "hex=" + f.hex())


def main():
    if len(sys.argv) < 2:
        print(__doc__); return 1
    cmd = sys.argv[1]
    args = sys.argv[2:]
    if cmd == "tx":
        cmd_tx(args)
    elif cmd == "msg":
        cmd_msg(args)
    elif cmd == "ack":
        cmd_ack(args)
    elif cmd == "rx":
        cmd_rx(args)
    elif cmd == "decode":
        cmd_decode(args)
    else:
        print(__doc__); return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
