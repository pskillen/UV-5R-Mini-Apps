#!/usr/bin/env python3
# tnc_probe.py — bench-test tool for the Open-UV5R-Mini "RNS TNC" app.
#
# Talks plain KISS to the radio over the programming cable, without RNS:
#   * sends the TNC parameters (TXDELAY, PERSISTENCE, SLOTTIME, TXTAIL)
#   * transmits an AX.25 UI test frame (--repeat times, --interval apart):
#     the radio appends the FCS, so what goes out on air is a complete frame
#     that any packet radio decoder (e.g. direwolf) can check
#   * prints every KISS frame the radio sends back (received from the air)
#
# Examples:
#   python3 tnc_probe.py --port /dev/ttyUSB0 --listen-only
#   python3 tnc_probe.py --port /dev/ttyUSB0 --call N0CALL-1 --repeat 5
#   python3 tnc_probe.py --port socket://127.0.0.1:5005 --call N0CALL-1
#     (BLE link: run ble_bridge.py and press 4 until the app shows BLE)
#
# STATUS: untested draft (v0.1), part of the RNS TNC proposal (issue #16).

import argparse
import sys
import threading
import time

FEND, FESC, TFEND, TFESC = 0xC0, 0xDB, 0xDC, 0xDD
CMD_DATA, CMD_TXDELAY, CMD_P, CMD_SLOTTIME, CMD_TXTAIL, CMD_READY = \
    0x00, 0x01, 0x02, 0x03, 0x04, 0x0F

CHUNK_BYTES = 192
CHUNK_INTERVAL = 0.020


def kiss_escape(data: bytes) -> bytes:
    out = bytearray()
    for b in data:
        if b == FEND:
            out += bytes([FESC, TFEND])
        elif b == FESC:
            out += bytes([FESC, TFESC])
        else:
            out.append(b)
    return bytes(out)


def kiss_frame(data: bytes) -> bytes:
    return bytes([FEND, CMD_DATA]) + kiss_escape(data) + bytes([FEND])


def kiss_command(cmd: int, value: int) -> bytes:
    return bytes([FEND, cmd, value & 0xFF, FEND])


def paced_write(serial, frame: bytes):
    for i in range(0, len(frame), CHUNK_BYTES):
        serial.write(frame[i:i + CHUNK_BYTES])
        time.sleep(CHUNK_INTERVAL)


def ax25_ui(dest: str, dest_ssid: int, src: str, src_ssid: int,
            info: str) -> bytes:
    """A UI frame WITHOUT the FCS: the radio appends it before transmitting."""
    def addr(call: str, ssid: int, last: bool) -> bytes:
        call = call.upper()[:6].ljust(6)
        a = bytearray(c << 1 for c in call.encode("ascii"))
        a.append(0x60 | ((ssid & 0x0F) << 1) | (0x01 if last else 0x00))
        return bytes(a)
    return (addr(dest, dest_ssid, False) + addr(src, src_ssid, True)
            + bytes([0x03, 0xF0]) + info.encode("ascii", "replace"))


def reader(serial) -> None:
    buf = bytearray()
    esc = 0
    while True:
        try:
            chunk = serial.read(64)
        except Exception as e:
            print("read error:", e, file=sys.stderr)
            return
        if not chunk:
            continue
        for byte in chunk:
            b = byte & 0xFF
            if b == FEND:
                if len(buf) >= 2 and buf[0] == CMD_DATA:
                    body = bytes(buf[1:])
                    text = body.decode("ascii", "replace")
                    print(f"\n<< KISS RX {len(body):3d} B  hex={body.hex()}"
                          f"  ascii={text!r}")
                elif buf and buf[0] != CMD_DATA:
                    print(f"<< KISS cmd 0x{buf[0]:02X} data={bytes(buf[1:]).hex()}")
                buf = bytearray()
                esc = 0
                continue
            if esc:
                if b == TFEND:
                    b = FEND
                elif b == TFESC:
                    b = FESC
                esc = 0
            elif b == FESC:
                esc = 1
                continue
            buf.append(b)


def main() -> int:
    ap = argparse.ArgumentParser(
        description="KISS bench probe for the UV-5R Mini RNS TNC app")
    ap.add_argument("--port", required=True, help="serial port (e.g. /dev/ttyUSB0) or URL (socket://127.0.0.1:5005)")
    ap.add_argument("--speed", type=int, default=115200)
    ap.add_argument("--txdelay", type=int, default=300, help="ms")
    ap.add_argument("--persistence", type=int, default=63)
    ap.add_argument("--slottime", type=int, default=300, help="ms")
    ap.add_argument("--txtail", type=int, default=30, help="ms")
    ap.add_argument("--call", default="N0CALL-1", help="your callsign+ssid")
    ap.add_argument("--dest", default="CQ", help="destination callsign+ssid")
    ap.add_argument("--text", default="RNS TNC bench test")
    ap.add_argument("--repeat", type=int, default=3, help="frames to send")
    ap.add_argument("--interval", type=float, default=5.0, help="seconds between frames")
    ap.add_argument("--listen-only", action="store_true")
    args = ap.parse_args()

    import serial as pyserial
    kw = dict(bytesize=8, parity="N", stopbits=1, timeout=0.1)
    if "://" in args.port:
        s = pyserial.serial_for_url(args.port, args.speed, **kw)
    else:
        s = pyserial.Serial(args.port, args.speed, **kw)
    print(f"opened {args.port} at {args.speed} 8N1")

    t = threading.Thread(target=reader, args=(s,), daemon=True)
    t.start()

    if not args.listen_only:
        for cmd, val in ((CMD_TXDELAY, args.txdelay // 10),
                         (CMD_P, args.persistence),
                         (CMD_SLOTTIME, args.slottime // 10),
                         (CMD_TXTAIL, args.txtail // 10)):
            s.write(kiss_command(cmd, val))
        print(f"sent TNC params: TXDELAY={args.txdelay}ms "
              f"P={args.persistence} SLOTTIME={args.slottime}ms "
              f"TXTAIL={args.txtail}ms")

        def one_call(call: str) -> bytes:
            call, _, ssid = call.partition("-")
            return (call, int(ssid) if ssid else 0)

        dcall, dssid = one_call(args.dest)
        scall, sssid = one_call(args.call)
        frame = ax25_ui(dcall, dssid, scall, sssid, args.text)
        print(f"sending {args.repeat} AX.25 UI frame(s) of {len(frame)} B "
              f"(+FCS on air) every {args.interval}s — listen on another "
              f"receiver or check the app counters")
        for n in range(args.repeat):
            paced_write(s, kiss_frame(frame))
            print(f"frame {n + 1}/{args.repeat} sent")
            if n < args.repeat - 1:
                time.sleep(args.interval)
        print("done; listening for received frames (Ctrl+C to quit)")

    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        print("\nbye")
    return 0


if __name__ == "__main__":
    sys.exit(main())
