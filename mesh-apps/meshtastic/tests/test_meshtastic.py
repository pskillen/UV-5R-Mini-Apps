"""Drive the real app through Open-UV5R-Mini's simulated controller and LCD."""
import os
from pathlib import Path
from struct import pack
import subprocess
import tempfile
from uuid import UUID

APP = Path(__file__).resolve().parents[1]
FW = Path(os.environ.get("UV5R_FW", APP.parents[2] / "Open-UV5R-Mini")).resolve()
SERVICE, TO, FROM, NUM = [UUID(x).bytes[::-1] for x in (
    "6ba1b218-15a8-461f-9fa8-5dcae273eafd", "f75c76d2-129e-4dad-a1dd-7866124401e7",
    "2c55e69e-4993-11ed-b878-0242ac120002", "ed9da18c-a800-4f66-a670-aa7547e34453")]
ADDR = bytes.fromhex("ac1234567890")


def varint(x):
    return bytes([x]) if x < 128 else bytes([128 | (x & 127)]) + varint(x >> 7)


def number(tag, n):
    return varint(tag << 3) + varint(n)


def blob(tag, b):
    return varint(tag << 3 | 2) + varint(len(b)) + b


def fixed(tag, n):
    return varint(tag << 3 | 5) + pack("<I", n)


def text(body, dest=0xffffffff, channel=0, ident=3, port=1):
    data = number(1, port) + blob(2, body)
    return blob(2, fixed(1, 42) + fixed(2, dest) + number(3, channel) + blob(4, data)
                + fixed(6, ident) + fixed(7, 1725022800))


def run(exe):
    env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0", UBSAN_OPTIONS="halt_on_error=1")
    proc = subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env)
    frames, raw = [], bytearray()

    def cmd(s):
        proc.stdin.write(s + "\n")
        proc.stdin.flush()
        lines = []
        for line in proc.stdout:
            line = line.strip()
            if line == ".":
                return lines
            if line.startswith("out "):
                _, handle, first, payload = line.split()
                assert handle == "1" and (first == "1") == (not raw)
                assert len(payload) <= 54
                raw.extend(bytes.fromhex(payload))
                if len(raw) == 4 + int.from_bytes(raw[:2], "little"):
                    assert raw[2:4] == b"\x04\0"
                    frames.append(bytes(raw[4:]))
                    raw.clear()
            else:
                lines.append(line)
        raise AssertionError("host exited at " + s)

    def expect(b):
        assert frames and frames[0] == b, (frames, b)
        frames.pop(0)

    def tick(n=2):
        return cmd(f"T {n}")

    def att(b):
        frame = pack("<HH", len(b), 4) + b
        for i in range(0, len(frame), 27):
            cmd(f"A 1 {int(i == 0)} " + frame[i:i+27].hex())
        tick()

    def key(k):
        cmd("K " + k)
        tick()

    def screen(name):
        if os.environ.get("MESHTASTIC_SCREENS"):
            cmd("W " + str(Path(os.environ["MESHTASTIC_SCREENS"]) / (name + ".ppm")))

    def connect(mtu=247):
        cmd("R " + ADDR.hex() + "00020106")
        assert not any(x.startswith("connect") for x in cmd("K MENU"))
        cmd("R " + ADDR.hex() + "000201061107" + SERVICE.hex())
        cmd("R " + ADDR.hex() + "04080948696c6c746f70")
        cmd("R 10203040a9d2000201061107" + SERVICE.hex())
        cmd("R 10203040a9d204080952696467652031")
        cmd("R 012345678abc000201061107" + SERVICE.hex())
        cmd("R 012345678abc04050942617365")
        tick(101)
        screen("scan")
        cmd("K MENU")
        assert "connect 36 " + ADDR.hex() + " 1" in cmd("K MENU")
        cmd("E 3e13010001000001" + ADDR[::-1].hex() + "2400000090010000")
        tick()
        expect(bytes.fromhex("020502"))
        att(pack("<BH", 3, mtu))
        expect(bytes.fromhex("060100ffff0028") + SERVICE)
        att(bytes.fromhex("070c001b00"))
        # Multiple pages, different value handles, and a descriptor before CCCD.
        for start, decl, uuid, prop in [(12, 13, NUM, 18), (14, 18, FROM, 2), (19, 22, TO, 8)]:
            expect(pack("<BHHH", 8, start, 27, 0x2803))
            att(pack("<BBHBH", 9, 21, decl, prop, decl + 1) + uuid)
        expect(pack("<BHHH", 8, 23, 27, 0x2803))
        att(bytes.fromhex("010817000a"))
        expect(pack("<BHH", 4, 15, 17))
        att(bytes.fromhex("05010f00012910000229"))
        expect(bytes.fromhex("1210000100"))

    def deliver(data, mtu=247):
        expect(bytes.fromhex("0a1300"))
        for i in range(0, len(data)+1, mtu-1):
            if i:
                expect(pack("<BHH", 12, 19, i))
            att(bytes([13 if i else 11]) + data[i:i+mtu-1])

    tick()
    connect()
    att(b"\x13")
    config = frames.pop(0)
    assert config[:4] == bytes.fromhex("12170018") and len(config) == 8
    nonce = sum((b & 127) << (i * 7) for i, b in enumerate(config[4:]))
    assert config[4:] == varint(nonce)
    att(b"\x13")
    deliver(blob(3, number(1, 77)))
    deliver(blob(4, number(1, 42) + blob(2, blob(3, b"HILL")) + fixed(5, 1725022200)))
    deliver(blob(5, bytes(400)))
    # Only the primary channel can supply the current label.
    deliver(blob(10, blob(2, blob(3, b"Trail Crew")) + number(3, 1)))
    deliver(blob(10, number(1, 1) + blob(2, blob(3, b"Other")) + number(3, 2)))
    assert cmd("V") == ["view 0 0 Trail Crew"]
    deliver(number(7, nonce+1))
    assert cmd("?")[0].startswith("state 3 ")
    deliver(number(7, nonce))
    deliver(b"")
    assert cmd("?")[0].startswith("state 4 77 1 0 ")
    screen("ready")
    # FromNum can arrive while the previous read is still in flight.
    att(bytes.fromhex("1b0e0001000000"))
    att(bytes.fromhex("1b0e0002000000"))
    deliver(b"")
    deliver(text(b"FOR SOMEONE ELSE", dest=99, ident=500))
    deliver(text(b"OTHER CHANNEL", channel=1))
    deliver(text(b"TELEMETRY", port=67))
    deliver(b"\x12\xff\xff\xff")
    deliver(text(b"Meet at the north gate at 14:00."))
    deliver(text(b"Duplicate ID"))
    deliver(b"")
    state = cmd("?")
    assert state[0].startswith("state 4 77 1 1 ") and "peer 42 HILL 1725022800" in state
    assert state[-1] == "msg 42 Meet at the north gate at 14:00."
    screen("chat")
    key("0")
    screen("chats")
    assert cmd("V") == ["view 4 0 Trail Crew"]
    key("MENU")
    assert cmd("V") == ["view 0 0 Trail Crew"] and not frames
    att(bytes.fromhex("1b0e0003000000"))
    for i, name in enumerate([b"BASE", b"RDG1", b"WEST", b"LAKE", b"OAK"]):
        deliver(blob(4, number(1, 900+i) + blob(2, blob(3, name)) + fixed(5, 1725022140-i*1300)))
    deliver(b"")
    key("2")
    screen("peers")
    key("EXIT")
    key("1")
    for k in "666":
        key(k)
    tick(110)
    for k in "6606999092999":
        key(k)
    screen("reply")
    key("EXIT")
    assert not frames
    key("MENU")
    key("HASH")
    for k in "1234567890" * 6:
        key(k)
    screen("write")
    key("MENU")
    packet_id = int.from_bytes(frames[0][-4:], "little")
    assert packet_id
    expect(bytes.fromhex("121700") + blob(1, fixed(2, 0xffffffff)
           + blob(4, number(1, 1) + blob(2, b"1234567890"*6)) + fixed(6, packet_id)))
    assert cmd("?")[0].startswith("state 4 77 6 1 1 ")
    att(b"\x13")
    assert cmd("?")[0] == "state 4 77 6 2 0 WROTE TO NODE"
    deliver(b"")
    # Identical texts must not yield identical ToRadio writes. Never retry on
    # a missing ATT response, as the node may already have accepted it.
    tick(210)
    key("1")
    key("HASH")
    for k in "1234567890" * 6:
        key(k)
    key("MENU")
    assert int.from_bytes(frames[0][-4:], "little") != packet_id
    frames.pop(0)
    att(b"\x13")
    deliver(b"")
    tick(505)  # lost notification fallback
    deliver(text(b"A"*237, ident=4))
    key("4")
    key("4")
    for i in range(20):
        deliver(text(str(i).encode(), ident=i + 5))
    deliver(b"")
    assert cmd("?")[0].startswith("state 4 77 6 12 ") and "msg 42 19" in cmd("?")
    key("UP")
    key("0")
    key("EXIT")
    assert cmd("V") == ["view 0 1 Trail Crew"]
    key("0")
    key("MENU")
    assert cmd("V") == ["view 0 0 Trail Crew"]
    # Inbox uses the local node ID, not just "anything other than broadcast".
    att(bytes.fromhex("1b0e0004000000"))
    deliver(text(b"Are you nearby?", dest=77, ident=700))
    deliver(text(b"Not ours", dest=78, ident=701))
    deliver(b"")
    assert cmd("D") == ["thread 0 11 19"]
    key("0")
    screen("chats")
    key("DOWN")
    key("MENU")
    assert cmd("D") == ["thread 42 1 Are you nearby?"]
    screen("direct")
    key("2")
    # Move a different peer to the top after opening the menu.
    att(bytes.fromhex("1b0e0005000000"))
    deliver(blob(4, number(1, 900) + fixed(5, 1725024000)))
    deliver(b"")
    key("MENU")
    assert cmd("D") == ["thread 42 1 Are you nearby?"]
    key("1")
    for k in "999337777":
        key(k)
    screen("dmwrite")
    # A broadcast arrives during composition. A second one is still being read
    # at send time. Changing chats before the write response must be blocked.
    att(bytes.fromhex("1b0e0006000000"))
    deliver(text(b"New broadcast", ident=702))
    key("MENU")
    key("0")
    key("MENU")
    deliver(b"")
    dm_id = int.from_bytes(frames[0][-6:-2], "little")
    expect(bytes.fromhex("121700") + blob(1, fixed(2, 42)
           + blob(4, number(1, 1) + blob(2, b"YES")) + fixed(6, dm_id) + number(10, 1)))
    att(b"\x13")
    deliver(b"")
    assert cmd("D") == ["thread 42 2 YES"]
    key("0")
    key("UP")
    key("MENU")
    assert cmd("D") == ["thread 0 10 New broadcast"]
    key("3")
    screen("node")
    assert "disc 1 19" in cmd("K 9")
    tick()
    connect(23)
    att(bytes.fromhex("0112100005"))
    assert "PIN REQUIRED" in cmd("?")[0]
    key("MENU")
    connect()
    cmd("E 050400010013")
    tick()
    assert "LINK LOST" in cmd("?")[0]
    key("MENU")
    connect()
    tick(1002)
    assert "BLE TIMEOUT" in cmd("?")[0]
    key("MENU")
    connect(23)
    att(b"\x13")
    config = frames.pop(0)
    att(b"\x13")
    deliver(blob(3, number(1, 77)), 23)
    for i in range(40):
        deliver(blob(4, number(1, i+100) + fixed(5, 1711000000+i)), 23)
    deliver(b"\x38" + config[4:], 23)
    deliver(b"", 23)
    assert cmd("?")[0].startswith("state 4 77 32 0 ")
    assert cmd("?")[1].startswith("peer 139 ")
    key("2")
    for _ in range(6):
        key("DOWN")
    key("EXIT")
    key("1")
    for k in "234":
        key(k)
    key("MENU")
    assert not frames and "SHORTEN FOR BLE" in cmd("?")[0]
    key("1")
    key("STAR")
    key("MENU")
    assert len(frames.pop(0)) == 23
    tick(1002)
    assert "SEND UNKNOWN" in cmd("?")[0]
    assert not frames and not raw
    # PIN mode on an older system fails before connecting.
    key("MENU")
    cmd("R " + ADDR.hex() + "000201061107" + SERVICE.hex())
    tick()
    key("MENU")
    key("DOWN")
    key("MENU")
    assert "UPDATE SYSTEM FOR PIN" in cmd("?")[0]
    key("MENU")
    cmd("F 0")
    cmd("R " + ADDR.hex() + "000201061107" + SERVICE.hex())
    tick()
    key("MENU")
    key("DOWN")
    key("MENU")
    cmd("E 3e13010001000001" + ADDR[::-1].hex() + "2400000090010000")
    tick()
    assert not frames
    cmd("F 2")
    tick()
    def lcd():
        return tuple(map(int, cmd("J")[0].split()[1:]))
    before = lcd()
    tick(100)
    assert lcd() == before, ("PIN redraws in one idle second", lcd()[0] - before[0])
    for k in "001235": key(k)
    key("STAR")
    key("4")
    assert lcd() == (before[0], before[1] + 8), ("only the masked PIN row should change", before, lcd())
    screen("pin")
    key("MENU")
    assert "mock 1 1" in cmd("F 1")
    assert lcd()[0] == before[0] + 1  # switch once to Pairing...
    assert not frames
    cmd("F 3")
    tick()
    expect(bytes.fromhex("020502"))
    cmd("F 4")
    tick()
    assert "SECURITY LOST" in cmd("?")[0]
    proc.stdin.close()
    assert "left 0 0" in proc.stdout.read() and proc.wait() == 0
    print("PASS: scan, GATT discovery, sync, fragmented reads/writes, broadcasts, peer selection, DM isolation and replies, keypad, history, peers, retry, PIN refusal, disconnect, timeout and cleanup")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as d:
        host = Path(d) / "host"
        subprocess.run(["gcc", "-std=c11", "-g", "-O1", "-Wall", "-Wextra", "-Wno-attributes",
                        "-Wno-unused-variable", "-DREMOTE_ENABLE=0", '-DAPPFILE="host.h"',
                        "-I" + str(APP / "tests"), "-Itests", "-Itests/stubs", "-Isrc",
                        "-o", host, "tests/bitchat_host.c", "src/driver/crypt.c",
                        *("src/ui/" + x + ".c" for x in ("helper", "font", "userfont", "icons", "status", "textentry") if (FW / "src" / "ui" / (x + ".c")).exists()),
                        "-fsanitize=address,undefined", "-fno-omit-frame-pointer"], cwd=FW, check=True)
        run(host)
