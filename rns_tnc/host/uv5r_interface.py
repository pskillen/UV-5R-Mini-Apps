# UV5RInterface.py — Reticulum custom interface for the Open-UV5R-Mini "RNS TNC" app.
#
# STATUS: bench-tested on a real UV-5R Mini running the app (serial and BLE
# KISS paths, TX and an RNS 1.6.2 announce); the app's 1200/2200 receive
# decoder (2x sampling, FX.25 repair) came from TNC BLE 0.6 by KD8IAY (see
# rns_tnc/README.md); a two-node RF Reticulum link is still untested.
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
#     tick, so the write must be paced. This interface sends <= 192 bytes per
#     20 ms (FENDs only at the ends; data is escaped, so splitting is legal).
#   * Flow control mirrors stock KISSInterface exactly: interface_ready /
#     packet_queue / process_queue() on the radio's KISS READY (0x0F), with
#     the same 5 s unlock watchdog (KISSInterface.py:261-297, 336-351).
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


class UV5RInterface(Interface):

    CHUNK_BYTES    = 192    # serial bytes per paced write (radio ring = 256)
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
        self.id_callsign = c["id_callsign"] if "id_callsign" in c else None
        self.id_interval = int(c["id_interval"]) if "id_interval" in c else 600
        fc = c["flow_control"] if "flow_control" in c else True
        self.flow_control = fc if isinstance(fc, bool) else \
            str(fc).lower() in ("true", "yes", "on", "1")

        if self.port is None:
            raise ValueError("No port specified for the UV5R interface")

        self.HW_MTU = mtu
        self.MTU = mtu            # >= RNS's absolute minimum (219, Reticulum.py:93)
        self.bitrate = 1200       # what the AFSK channel actually runs at
        self.IN  = True
        self.OUT = True

        # Flow-control state, mirroring stock KISSInterface.py:121-129
        self.packet_queue = []
        self.interface_ready = True
        self.flow_control_timeout = 5
        self.flow_control_locked = time.time()
        self.first_tx = None

        self.wlock = threading.Lock()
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

    def process_outgoing(self, data):
        if len(data) > self.MTU:
            raise OverflowError("packet exceeds UV5RInterface MTU "
                                + str(self.MTU))
        if self.online:
            if self.interface_ready:
                if self.flow_control:
                    self.interface_ready = False
                    self.flow_control_locked = time.time()

                self._write_kiss_frame(data)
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

    def process_queue(self):
        # Stock semantics (KISSInterface.py:291-297)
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

    def _on_byte(self, byte):
        if byte == KISS.FEND:
            if self.in_frame:
                if self.rx_command == KISS.CMD_DATA and len(self.rx_buffer) > 0:
                    self.owner.inbound(bytes(self.rx_buffer), self)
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
        if len(self.rx_buffer) < self.HW_MTU:  # stock caps at HW_MTU too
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
