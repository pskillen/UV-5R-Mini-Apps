"""Run the Mini C app and Python relay together against a fake BLE companion."""
import asyncio
import os
from pathlib import Path
import subprocess
import sys
import tempfile

APP = Path(__file__).resolve().parents[1]
FW = Path(os.environ.get("UV5R_FW", APP.parents[2] / "Open-UV5R-Mini")).resolve()
sys.path.insert(0, str(APP))
import bridge

KEY = bytes.fromhex("11223344ABCD")


def contact(key, name, stamp, kind=1):
    return (b"\x03" + key.ljust(32, b"\0") + bytes([kind]) + bytes(66)
            + name.ljust(32, b"\0") + stamp.to_bytes(4, "little") + bytes(12))


class Node:
    is_connected = True

    def __init__(self):
        self.inbox = [b"\x08" + bytes(7) + b"Hill: Anyone near the summit?",
                      b"\x11" + bytes(3) + b"\x02" + bytes(6) + b"Bay: Arrived",
                      b"\x10" + bytes(3) + KEY + bytes(6) + b"Meet at the gate at 4?"]
        self.sent = []
        self.can_read = False

    async def start_notify(self, uuid, callback):
        assert uuid == bridge.TX
        self.notify = callback

    async def write_gatt_char(self, uuid, data, response):
        assert response and uuid == bridge.RX
        if data == b"\x01" + bytes(7) + b"UV5R Mini":
            replies = [b"\x05" + bytes(3) + b"ABCDEF" + bytes(48) + b"T1000-E"]
        elif data == b"\x04":
            replies = [b"\x02", contact(b"123456", b"Bay", 1725012800),
                       contact(b"123457", b"Relay", 1725012800, 2),
                       contact(KEY, b"Hill", 1725022800), b"\x04"]
        elif data == b"\x0a":
            assert self.can_read
            replies = [self.inbox.pop(0) if self.inbox else b"\x0a"]
        else:
            assert data[0] in (2, 3)
            self.sent.append(data)
            replies = [b"\x83", b"\x06" + bytes(9) if data[0] == 2 else b"\x00"]
        for reply in replies:
            self.notify(None, reply)


class Mini:
    is_connected = True

    def __init__(self, host):
        env = dict(os.environ, ASAN_OPTIONS="detect_leaks=0", UBSAN_OPTIONS="halt_on_error=1")
        self.proc = subprocess.Popen([host], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env)

    def cmd(self, command):
        self.proc.stdin.write(command + "\n")
        self.proc.stdin.flush()
        lines = []
        for line in self.proc.stdout:
            if line == ".\n":
                return lines
            if line.startswith("tx "):
                data = bytes.fromhex(line[3:])
                for i in range(0, len(data), 5):
                    self.notify(None, data[i:i+5])
            else:
                lines.append(line.strip())
        raise AssertionError("Host failed during " + command)

    def keys(self, *keys):
        for key in keys:
            self.cmd("K " + key)
            self.cmd("T 1")

    def screen(self, name):
        if d := os.environ.get("MESHCORE_SCREENS"):
            self.cmd("W " + str(Path(d) / (name + ".ppm")))

    async def start_notify(self, uuid, callback):
        self.notify = callback
        self.cmd("T 1")
        self.screen("wait")

    async def write_gatt_char(self, uuid, data, response):
        assert response and uuid == bridge.RX and len(data) <= 20
        self.cmd("L " + data.hex())
        self.cmd("T 1")

    def close(self):
        self.proc.stdin.close()
        assert "left 0 0" in self.proc.stdout.read() and self.proc.wait() == 0


async def run(host):
    node, mini = Node(), Mini(host)
    relay = bridge.Bridge(mini, node)
    task = asyncio.create_task(relay.run())

    async def settle():
        for _ in range(100):
            await asyncio.sleep(0)
        if task.done():
            task.result()

    try:
        await settle()
        assert mini.cmd("?") == ["2 0 2 0 -|-"]
        mini.screen("confirm")
        node.can_read = True
        mini.keys("MENU")
        await settle()
        assert mini.cmd("?") == ["3 0 2 1 Hill: Anyone near the summit?|-"]
        mini.screen("chat")
        mini.keys("0")
        mini.screen("chats")
        mini.keys("DOWN", "DOWN", "MENU")
        assert "3 2 2 1 Bay: Arrived" in mini.cmd("?")[0]
        mini.keys("1", "2", "3", "MENU")
        await settle()
        assert node.sent[0][:3] == b"\x03\0\x02" and node.sent[0][7:] == b"AD"
        mini.keys("2")
        mini.screen("peers")
        mini.keys("MENU")
        assert "3 256 2 1 Meet at the gate" in mini.cmd("?")[0]
        mini.screen("direct")
        mini.keys("1", "6", "6", "6", "5", "5")
        mini.screen("dmwrite")
        node.inbox.append(b"\x07" + b"123456" + bytes(6) + b"Hey!")
        node.notify(None, b"\x83")
        await settle()
        mini.keys("MENU", "0", "2")
        await settle()
        assert node.sent[1][:3] == b"\x02\0\0" and node.sent[1][7:] == KEY + b"OK"
        assert mini.cmd("?") == ["3 256 2 2 OK|NODE ACCEPTED"]
        mini.keys("UP")
        assert "Meet at the gate" in mini.cmd("?")[0]
        mini.keys("1", "2", "MENU")
        mini.cmd("X")
        mini.cmd("T 1")
        assert "SEND UNKNOWN" in mini.cmd("?")[0]
    finally:
        task.cancel()
        await asyncio.gather(task, return_exceptions=True)
        mini.close()

    mini = Mini(host)
    for _ in range(14):
        mini.cmd("L " + "41" * 20)
    mini.cmd("T 1")
    assert "BAD BRIDGE FRAME" in mini.cmd("?")[0]
    mini.close()
    assert bridge.message(b"\x07" + KEY + b"\x01\x02" + bytes(8) + b"A\nB") == "D11223344ABCDA?B"
    assert bridge.message(b"\x11\x00") is None
    assert not bridge.contacts([contact(KEY, b"one", 1), contact(KEY, b"two", 2)])
    for bad in ("D11223344ABCDx", "C07x", "C00x\n", "C00" + "x"*61, "!restart"):
        assert bridge.outgoing(bad, set(), {"00"}, 1) is None
    print("PASS: PC bridge, inbox confirmation, contacts, channels, DM routing, malformed input and disconnect")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as d:
        host = Path(d) / "host"
        subprocess.run(["gcc", "-std=c11", "-g", "-O1", "-Wall", "-Wextra", "-Wno-attributes",
                        "-Wno-unused-variable", "-DREMOTE_ENABLE=0", '-DAPPFILE="host.h"',
                        "-I" + str(APP / "tests"), "-Itests", "-Itests/stubs", "-Isrc",
                        "-o", host, "tests/bitchat_host.c", "src/driver/crypt.c",
                        *("src/ui/" + x + ".c" for x in ("helper", "font", "userfont", "icons", "status", "textentry") if (FW / "src" / "ui" / (x + ".c")).exists()),
                        "-fsanitize=address,undefined", "-fno-omit-frame-pointer"], cwd=FW, check=True)
        asyncio.run(run(host))
