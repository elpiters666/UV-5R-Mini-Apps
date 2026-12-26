# UV5RInterface.py — Reticulum custom interface for the Open-UV5R-Mini "RNS TNC" app.
#
# STATUS: bench-tested on a real UV-5R Mini running the app (serial and BLE
# KISS paths, TX and an RNS 1.6.2 announce); the app's 1200/2200 receive
# decoder (2x sampling, FX.25 repair) came from TNC BLE 0.6 by KD8IAY (see
# rns_tnc/README.md). A two-node RF Reticulum/LXMF link was validated on a
# HackRF One emulated peer at 144.390 MHz and 432.500 MHz (see
# rns_tnc/host/BENCHMARKS.md); the radio RX path on NRFB remains intermittent
# and needs retries, especially on VHF and for air frames above ~200 B.
#
# How RNS loads it (verified against RNS master, RNS/Reticulum.py:1399-1424):
#   An interface whose "type" is not one of the built-ins is loaded from the
#   user's interface directory: RNS exec()s
#     ~/.reticulum/interfaces/<type>.py
#   with the globals Interface (the class) and RNS injected, reads the
#   module-level `interface_class` variable, and instantiates it as
#     interface_class(RNS.Transport, interface_config)
#   where interface_config is the section from the .rns config (RNS injects
#   "name" and "selected_interface_mode" into it first, Reticulum.py:1324-1327).
#
#   1. Save this file as      ~/.reticulum/interfaces/UV5RInterface.py
#   2. Add under the top-level `[interfaces]` section of the .rns config
#      (see config-snippet.rns):
#        [[UV-5R Mini TNC]]
#          type = UV5RInterface
#          interface_enabled = True
#          port = /dev/ttyUSB0
#          speed = 115200
#      Cable uses the serial device; the app's BLE serial link (press 4 to
#      swap cable/BLE) uses ble_bridge.py:
#        port = socket://127.0.0.1:5005
#   3. Programmatic instantiation also works (Transport.add_interface,
#      RNS/Transport.py:714):
#        i = UV5RInterface(RNS.Transport, {"name": "uv5r", "port": "/dev/ttyUSB0"})
#        RNS.Transport.add_interface(i)
#
# Why a custom interface instead of the stock KISSInterface / AX25KISSInterface:
#   * Stock interfaces hardcode HW_MTU = 564 (KISSInterface.py:102,
#     AX25KISSInterface.py:110) and the .rns config has no "mtu" option for
#     them: RNS would send RNS.MTU (500) sized packets into the radio's
#     224-byte payload cap (set by its RX modem FIFO, FSKRX_LEN = 250, minus
#     FCS and bit-stuffing headroom; RNS's absolute minimum MTU is 219,
#     Reticulum.py:93). This interface caps MTU at 224 and declares it as
#     FIXED_MTU: RNS only size-clamps links to HW_MTU for fixed/autoconfigured
#     interfaces (Transport.next_hop_interface_hw_mtu, Transport inbound link
#     requests), so without FIXED_MTU link requests signal 500 and packets
#     over 224 B reach process_outgoing() and raise OverflowError.
#     Note that plain (non-link) packets are still sized by RNS's global MTU
#     (500); links and resources use the negotiated 224 B MTU, small announces
#     and path requests fit directly.
#   * Stock interfaces write each frame with a single serial.write() call
#     (KISSInterface.py:273). A max-size escaped frame is ~510 bytes, but the
#     radio's serial ring is 256 bytes and its app drains it every <= 20 ms
#     tick, so the write must be paced. This interface sends <= 48 bytes per
#     20 ms (FENDs only at the ends; data is escaped, so splitting is legal).
#   * Flow control mirrors stock KISSInterface (interface_ready /
#     packet_queue / process_queue() on KISS READY 0x0F); the unlock watchdog
#     defaults to 5 s (stock) and can be raised with flow_control_timeout.
#   * RNS Resource can call process_outgoing() from several worker threads.
#     The ready flag, fragment queue and packet queue are serialized with a
#     re-entrant lock; without it two packets can both pass the ready check
#     and the radio (which skips DATA while its one frame is in flight) then
#     drops frames and the bridge sends extra READYs that cascade drops.
#   * Android/embedded: subclass and override _open_serial() to plug in
#     usb-serial-for-android instead of pyserial.
#   * Optional station ID beacon (id_callsign / id_interval), sent from the
#     first transmission onwards, like stock.

import time
import threading

import RNS
from RNS.Interfaces.Interface import Interface


class KISS:
    FEND           = 0xC0
    FESC           = 0xDB
    TFEND          = 0xDC
    TFESC          = 0xDD
    CMD_DATA       = 0x00
    CMD_TXDELAY    = 0x01   # 10 ms units
    CMD_P          = 0x02
    CMD_SLOTTIME   = 0x03   # 10 ms units
    CMD_TXTAIL     = 0x04   # 10 ms units
    CMD_FULLDUPLEX = 0x05
    CMD_READY      = 0x0F   # Reticulum flow control
    CMD_RETURN     = 0xFF


# Optional interface-level fragmentation (config `fragment = True`):
# Reticulum's network MTU is the global RNS.Reticulum.MTU (500 B). Links
# negotiate the interface's real HW_MTU natively (fixed MTU 224 B), so
# link/Resource traffic is already split into 143 B resource parts (<=207 B
# link packets) by Reticulum Resource; this interface keeps that native link
# MTU instead of pretending 500 B. Packets sized from the global MTU that are
# not link packets (announces ~224 B, opportunistic LXMF) can exceed the air
# budget; in addition this radio's NRFB RX decoder is much more reliable on
# short air frames, so when fragment=True the interface splits any upper
# packet above FRAG_MAX_FRAME (180 B) into UVF1 fragments <=180 B, reassembles
# at the peer interface, and hands the original packet to Reticulum before
# Transport validation. The radio app stays a transparent KISS TNC; upper
# layers stay standard (RNS/LXMF/Sideband untouched). Both ends must enable
# fragment = True for traffic above the fragment frame budget.
FRAG_MAGIC = b"UVF1"
FRAG_HDR = 9          # magic(4) + idx(1) + total(1) + msg_id(1) + orig_len(2)
FRAG_PAD_MIN = 16     # radio app RX requires air frame >=18 B (payload + FCS)
# NRFB RX decoder reliability degrades on long air frames (bench: <=180 B
# reliable, >=213 B mostly lost), even though the app KISS payload cap is
# 224 B. Split any upper packet above this frame budget; the peer interface
# reassembles it before delivery, so link MTU stays 224 and upper layers see
# the same packet. Short frames also keep HDLC bit-stuffing inside FSKRX_LEN.
# The fragment header is 9 bytes: magic 'UVF1' + index(1) + total(1) +
# msg_id(1) + original length(2 big-endian). Fragments shorter than 18 B
# payload+FCS are padded to 16 B because the radio app RX ignores air frames
# below its AX25_MIN_FRAME (18 B).
FRAG_MAX_FRAME = 180


class UV5RInterface(Interface):

    @property
    def HW_MTU(self):
        ctx = getattr(self, "_mtu_ctx", None)
        override = getattr(ctx, "delivery_mtu", None) if ctx else None
        if override is not None:
            return override
        return getattr(self, "_hw_mtu", None)

    @HW_MTU.setter
    def HW_MTU(self, value):
        self._hw_mtu = value

    CHUNK_BYTES    = 48     # serial bytes per paced write (radio ring = 256; conservative for overruns)
    CHUNK_INTERVAL = 0.020  # seconds between paced writes (radio tick <= 20 ms)
    # RNS only clamps a link's MTU to HW_MTU when the interface declares it as
    # fixed (Transport.next_hop_interface_hw_mtu / Transport inbound link
    # request); without it link requests signal RNS.Reticulum.MTU (500) and
    # packets too big for the radio reach process_outgoing().
    FIXED_MTU      = True

    def __init__(self, owner, configuration):
        super().__init__()
        self.owner = owner
        c = Interface.get_config_obj(configuration)

        self.name = c["name"] if "name" in c else "UV5R"
        self.port = c["port"] if "port" in c else None
        speed     = int(c["speed"]) if "speed" in c else 115200
        txdelay   = int(c["txdelay"]) if "txdelay" in c else 300
        persistence = int(c["persistence"]) if "persistence" in c else 63
        slottime  = int(c["slottime"]) if "slottime" in c else 300
        txtail    = int(c["txtail"]) if "txtail" in c else 30
        mtu       = int(c["mtu"]) if "mtu" in c else 224
        fr = c["fragment"] if "fragment" in c else False
        self.fragment = fr if isinstance(fr, bool) else \
            str(fr).lower() in ("true", "yes", "on", "1")
        self.id_callsign = c["id_callsign"] if "id_callsign" in c else None
        self.id_interval = int(c["id_interval"]) if "id_interval" in c else 600
        fc = c["flow_control"] if "flow_control" in c else True
        self.flow_control = fc if isinstance(fc, bool) else \
            str(fc).lower() in ("true", "yes", "on", "1")
        if self.fragment:
            # Fragmentation needs one frame in flight to keep fragment order.
            self.flow_control = True

        if self.port is None:
            raise ValueError("No port specified for the UV5R interface")

        self.air_mtu = mtu        # physical radio KISS payload cap (224 B)
        ff = int(c["fragment_frame"]) if "fragment_frame" in c else FRAG_MAX_FRAME
        self.frag_frame = max(FRAG_HDR + 1, min(self.air_mtu, ff)) \
            if self.fragment and self.air_mtu > FRAG_HDR else self.air_mtu
        # fragment_frame: optional override of FRAG_MAX_FRAME (180 default),
        # clamped to [FRAG_HDR+1, air_mtu]. fragment_gap: optional pause after
        # READY before the next fragment (seconds, default 0); helps slow/BLE
        # hosts that block while draining notifications. Neither changes the
        # upper-layer Reticulum/LXMF/Sideband contract.
        # Links negotiate the radio's real air MTU natively (Reticulum's
        # per-interface HW_MTU signalling + MTU discovery), so link/Resource
        # packets fit single air frames and are not fragmented. Only packets
        # sized from RNS's global MTU (500) that are not link packets, such as
        # announces and opportunistic LXMF messages, can exceed air_mtu; the
        # interface fragmentation layer below splits/reassembles those.
        # Transport.preprocess_inbound validates every reassembled packet
        # against interface.HW_MTU, so during delivery of a reassembled packet
        # on this thread HW_MTU is temporarily exposed as RNS.Reticulum.MTU.
        self.HW_MTU = self.air_mtu
        self.MTU = RNS.Reticulum.MTU if self.fragment else self.air_mtu
        self._rx_cap = RNS.Reticulum.MTU if self.fragment else self.air_mtu
        self._mtu_ctx = threading.local()
        self.bitrate = 1200       # what the AFSK channel actually runs at
        self.IN  = True
        self.OUT = True

        # Flow-control state, mirroring stock KISSInterface.py:121-129
        self.packet_queue = []
        self.interface_ready = True
        self.flow_control_timeout = int(c["flow_control_timeout"]) \
            if "flow_control_timeout" in c else 5
        self.fragment_gap = float(c["fragment_gap"]) \
            if "fragment_gap" in c else 0.0
        self.flow_control_locked = time.time()
        self.first_tx = None
        self._tx_frames = []      # remaining fragments of the current packet
        self._tx_msg_id = 0
        self._rx_frags = {}       # msg_id -> {total, orig_len, parts, time}
        self._rx_clean = time.time()

        self.wlock = threading.Lock()
        self._tx_lock = threading.RLock()
        self.in_frame = False
        self.got_command = False
        self.rxb = 0
        self.rx_command = 0
        self.rx_buffer = bytearray()

        self._open_serial(self.port, speed)

        # TNC parameters, like any KISS modem at connect time
        self._command(KISS.CMD_TXDELAY, txdelay // 10)
        self._command(KISS.CMD_P, persistence)
        self._command(KISS.CMD_SLOTTIME, slottime // 10)
        self._command(KISS.CMD_TXTAIL, txtail // 10)

        self.read_thread = threading.Thread(target=self._read_loop, daemon=True)
        self.read_thread.start()

        if self.id_callsign and self.id_interval > 0:
            threading.Thread(target=self._id_loop, daemon=True).start()

        RNS.log("UV5RInterface " + str(self.name) + " started on "
                + str(self.port), RNS.LOG_INFO)

    # --------------------------------------------------- serial + beacon ----

    def _open_serial(self, port, speed):
        import serial as pyserial     # pyserial, PC only
        kw = dict(bytesize=8, parity="N", stopbits=1, timeout=0.05)
        if "://" in port:             # e.g. socket://127.0.0.1:5005 (BLE bridge)
            self.serial = pyserial.serial_for_url(port, speed, **kw)
        else:
            self.serial = pyserial.Serial(port, speed, **kw)
        self.online = True

    def _id_loop(self):
        text = ("id " + str(self.id_callsign)).encode("ascii", "replace")
        while True:
            time.sleep(1)
            if self.first_tx is None:
                continue              # stock also waits for the first TX
            if time.time() > self.first_tx + self.id_interval:
                self.first_tx = time.time()
                try:
                    self.process_outgoing(text)
                except Exception as e:
                    RNS.log("UV5RInterface ID beacon failed: " + str(e),
                            RNS.LOG_ERROR)

    # ------------------------------------------------------- outgoing ----

    def _make_frames(self, data):
        if not self.fragment or len(data) <= self.frag_frame:
            return [bytes(data)]
        chunk = self.frag_frame - FRAG_HDR
        if chunk <= 0 or len(data) > 65535:
            raise OverflowError("packet cannot be fragmented on UV5R")
        total = (len(data) + chunk - 1) // chunk
        if total > 255:
            raise OverflowError("packet needs too many UV5R fragments")
        mid = self._tx_msg_id & 0xFF
        self._tx_msg_id = (self._tx_msg_id + 1) & 0xFF
        frames = []
        for i in range(total):
            part = data[i * chunk:(i + 1) * chunk]
            frame = (FRAG_MAGIC + bytes([i, total, mid])
                     + len(data).to_bytes(2, "big") + part)
            if len(frame) < FRAG_PAD_MIN:
                # radio app RX drops air frames shorter than 18 B (payload+FCS)
                frame += b"\x00" * (FRAG_PAD_MIN - len(frame))
            frames.append(frame)
        return frames

    def process_outgoing(self, data):
        if len(data) > self.MTU:
            raise OverflowError("packet exceeds UV5RInterface MTU "
                                + str(self.MTU))
        # RNS Resource can submit several packets concurrently from worker
        # threads. Serialize interface_ready/_tx_frames/packet_queue so two
        # packets cannot both pass the ready check and overflow the one-frame
        # TNC flow control (it makes the radio skip frames and queues garbage).
        with self._tx_lock:
            if self.online:
                if self.interface_ready:
                    if self.flow_control:
                        self.interface_ready = False
                        self.flow_control_locked = time.time()

                    frames = self._make_frames(data)
                    self._tx_frames = frames[1:]
                    self._write_kiss_frame(frames[0])
                    self.txb += len(data)

                    if self.first_tx is None:
                        self.first_tx = time.time()
                else:
                    self.queue(data)      # radio is still TXing; send after READY

    def _write_kiss_frame(self, data):
        frame = bytes([KISS.FEND, KISS.CMD_DATA]) \
                + self._escape(data) + bytes([KISS.FEND])
        # Paced write, <= CHUNK_BYTES per CHUNK_INTERVAL. FENDs never appear
        # inside the frame (data is escaped), so splitting is legal KISS.
        with self.wlock:
            for i in range(0, len(frame), self.CHUNK_BYTES):
                self.serial.write(frame[i:i + self.CHUNK_BYTES])
                time.sleep(self.CHUNK_INTERVAL)

    def _escape(self, data):
        out = bytearray()
        for b in data:
            if b == KISS.FEND:
                out += bytes([KISS.FESC, KISS.TFEND])
            elif b == KISS.FESC:
                out += bytes([KISS.FESC, KISS.TFESC])
            else:
                out.append(b)
        return bytes(out)

    def _command(self, cmd, value):
        with self.wlock:
            self.serial.write(bytes([KISS.FEND, cmd, value & 0xFF, KISS.FEND]))

    def queue(self, data):
        self.packet_queue.append(data)

    def _gap_wait(self):
        # Optional inter-fragment pause, keeping flow_control_locked fresh
        # while sleeping so the watchdog does not queue the next packet.
        end = time.time() + self.fragment_gap
        while time.time() < end:
            if self.flow_control:
                self.flow_control_locked = time.time()
            time.sleep(min(0.05, end - time.time()))

    def process_queue(self):
        # Stock semantics (KISSInterface.py:291-297), plus next fragment of
        # the current upper-layer packet when fragmentation is enabled.
        with self._tx_lock:
            if self._tx_frames:
                if self.flow_control:
                    self.flow_control_locked = time.time()
                frame = self._tx_frames.pop(0)
                if self.fragment_gap > 0: self._gap_wait()
                self._write_kiss_frame(frame)
                return
            if len(self.packet_queue) > 0:
                data = self.packet_queue.pop(0)
                self.interface_ready = True
                self.process_outgoing(data)
            elif len(self.packet_queue) == 0:
                self.interface_ready = True

    # -------------------------------------------------------- incoming ----

    def _read_loop(self):
        try:
            while self.online:
                chunk = self.serial.read(64)
                if self.fragment and time.time() > self._rx_clean + 5.0:
                    self._rx_clean = time.time()
                    now = time.time()
                    self._rx_frags = {k: v for k, v in self._rx_frags.items()
                                      if now - v["time"] < 15.0}
                # Same unlock watchdog as stock KISSInterface.py:344-351
                if self.flow_control and not self.interface_ready:
                    if time.time() > self.flow_control_locked \
                            + self.flow_control_timeout:
                        RNS.log("Interface " + str(self.name) + " unlocking "
                                "flow control due to time-out; the radio may "
                                "have missed a READY", RNS.LOG_WARNING)
                        self.process_queue()
                if not chunk:
                    continue
                for byte in chunk:
                    self._on_byte(byte & 0xFF)
        except Exception as e:
            RNS.log("UV5RInterface read loop stopped: " + str(e),
                    RNS.LOG_ERROR)

    def _deliver(self, data):
        if self.fragment and len(data) > self.air_mtu:
            self._mtu_ctx.delivery_mtu = RNS.Reticulum.MTU
            try:
                self.owner.inbound(data, self)
            finally:
                self._mtu_ctx.delivery_mtu = None
        else:
            self.owner.inbound(data, self)

    def _inbound_payload(self, payload):
        if self.fragment and payload[:4] == FRAG_MAGIC and len(payload) >= FRAG_HDR:
            idx = payload[4]
            total = payload[5]
            mid = payload[6]
            orig_len = int.from_bytes(payload[7:9], "big")
            chunk = self.frag_frame - FRAG_HDR
            if (chunk <= 0 or total < 2 or idx >= total or
                    orig_len <= self.frag_frame or orig_len > 65535 or
                    total != (orig_len + chunk - 1) // chunk):
                return
            e = self._rx_frags.get(mid)
            if e is None or e["total"] != total or e["orig_len"] != orig_len:
                e = {"total": total, "orig_len": orig_len,
                     "parts": {}, "time": time.time()}
                self._rx_frags[mid] = e
            expected = chunk if idx < total - 1 else orig_len - chunk * (total - 1)
            if len(payload) < FRAG_HDR + expected:
                return
            e["parts"][idx] = payload[FRAG_HDR:FRAG_HDR + expected]
            if len(e["parts"]) == total:
                del self._rx_frags[mid]
                data = b"".join(e["parts"][i] for i in range(total))
                if len(data) == orig_len:
                    self._deliver(data)
            return
        self._deliver(payload)

    def _on_byte(self, byte):
        if byte == KISS.FEND:
            if self.in_frame:
                if self.rx_command == KISS.CMD_DATA and len(self.rx_buffer) > 0:
                    self._inbound_payload(bytes(self.rx_buffer))
                elif self.rx_command == KISS.CMD_READY:
                    # the radio transmitted (or dropped) the frame in flight
                    self.process_queue()
            self.in_frame = True
            self.got_command = False
            self.rx_command = 0
            self.rx_buffer = bytearray()
            self.rxb = 0
            return
        if not self.in_frame:
            return
        if not self.got_command:
            self.rx_command = byte & 0x0F     # strip the port nibble
            self.got_command = True
            return
        if byte == KISS.FESC:
            self.rxb = KISS.FESC
            return
        if self.rxb == KISS.FESC:
            if byte == KISS.TFEND:
                byte = KISS.FEND
            elif byte == KISS.TFESC:
                byte = KISS.FESC
            self.rxb = 0
        if len(self.rx_buffer) < self._rx_cap:
            self.rx_buffer.append(byte)

    # ------------------------------------------------------- lifecycle ----

    def detach(self):
        self.online = False
        try:
            self.serial.close()
        except Exception:
            pass


# RNS's external-interface loader picks the class up from this module-level
# variable (RNS/Reticulum.py:1418): it exec()s this file and instantiates
# interface_class(RNS.Transport, interface_config).
interface_class = UV5RInterface
