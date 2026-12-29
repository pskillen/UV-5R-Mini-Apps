# /// script
# requires-python = ">=3.11"
# dependencies = ["bleak>=1.0,<4"]
# ///
"""Local Bluetooth bridge for the Open UV-5R Mini MESHCORE app."""
import argparse
import asyncio
from collections import Counter
import re
import sys
import time

RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"
TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"


def printable(raw, limit):
    text = raw.split(b"\0", 1)[0].decode("utf-8", "replace")
    return "".join(c if " " <= c <= "~" else "?" for c in text)[:limit]


def prefix(key):
    return key[:6].hex().upper()


def contacts(frames):
    """Only chat companions, newest advert first. Reject ambiguous prefixes."""
    rows = []
    for f in frames:
        if len(f) < 136 or f[0] != 3:
            raise ValueError("Incomplete contact. Check Bluetooth MTU and companion firmware.")
        key = prefix(f[1:7])
        rows.append((int.from_bytes(f[132:136], "little"), key, f[33], printable(f[100:132], 9)))
    counts = Counter(key for _, key, _, _ in rows)
    return [(key, stamp, name or key[:9]) for stamp, key, kind, name in sorted(rows, reverse=True)
            if kind == 1 and counts[key] == 1][:64]


def message(frame):
    # v3 inserts SNR and two reserved bytes before the normal payload.
    code = frame[0]
    data = frame[4:] if code in (16, 17) else frame[1:]
    if code in (7, 16) and len(data) >= 12 and data[7] in (0, 2):
        offset = 16 if data[7] == 2 else 12
        return "D" + prefix(data) + (printable(data[offset:], 237) or "(empty)")
    if code in (8, 17) and len(data) >= 7 and data[2] == 0:
        return f"C{data[0]:02X}" + (printable(data[7:], 237) or "(empty)")
    return None


def outgoing(line, peers, channels, now):
    """Construct plain text only. Never pass arbitrary radio bytes to the node."""
    stamp = now.to_bytes(4, "little")
    if re.fullmatch(r"D[0-9A-F]{12}[ -~]{1,60}", line) and line[1:13] in peers:
        return b"\x02\0\0" + stamp + bytes.fromhex(line[1:13]) + line[13:].encode("ascii")
    if re.fullmatch(r"C[0-9A-F]{2}[ -~]{1,60}", line) and line[1:3] in channels:
        return b"\x03\0" + bytes.fromhex(line[1:3]) + stamp + line[3:].encode("ascii")
    return None


class Bridge:
    def __init__(self, mini, node):
        self.mini, self.node = mini, node
        self.lines = bytearray()
        self.ack = asyncio.Event()
        self.commands = asyncio.Queue()
        self.responses = asyncio.Queue()
        self.wake = asyncio.Event()

    def from_mini(self, _, data):
        self.lines.extend(data)
        while b"\n" in self.lines:
            line, _, self.lines = self.lines.partition(b"\n")
            if line == b"+":
                self.ack.set()
            else:
                self.commands.put_nowait(line.decode("ascii", "replace"))
                self.wake.set()
        if len(self.lines) > 80:
            self.lines.clear()

    def from_node(self, _, data):
        if data and data[0] == 0x83:  # new messages waiting
            self.wake.set()
        elif data and data[0] < 0x80:
            self.responses.put_nowait(bytes(data))

    async def display(self, line):
        self.ack.clear()
        data = (line + "\n").encode("ascii")
        for i in range(0, len(data), 20):
            await self.mini.write_gatt_char(RX, data[i:i+20], response=True)
        await asyncio.wait_for(self.ack.wait(), 5)

    async def response(self, *expected):
        frame = await asyncio.wait_for(self.responses.get(), 10)
        if frame[0] not in expected:
            raise ValueError(f"Unexpected companion reply 0x{frame[0]:02X}")
        return frame

    async def request(self, data, *expected):
        # A single ATT write is one complete MeshCore command.
        await self.node.write_gatt_char(RX, data, response=True)
        return await self.response(*expected)

    async def run(self):
        await self.mini.start_notify(TX, self.from_mini)
        await self.display("?")
        await self.node.start_notify(TX, self.from_node)
        info = await self.request(b"\x01" + bytes(7) + b"UV5R Mini", 5)
        if len(info) < 58:
            raise ValueError("Incomplete node info. Check Bluetooth MTU.")
        await self.display("N" + prefix(info[4:10]) + (printable(info[58:], 21) or "MeshCore"))
        await self.request(b"\x04", 2)
        frames = []
        heartbeat = time.monotonic()
        while (f := await self.response(3, 4))[0] == 3:
            frames.append(f)
            if time.monotonic() - heartbeat >= 6:
                await self.display(".")
                heartbeat = time.monotonic()
        peers = set()
        channels = {"00"}
        for key, stamp, name in contacts(frames):
            await self.display(f"P{key}{stamp:08X}{name}")
            peers.add(key)
        await self.display("R")
        print(f"{len(peers)} contacts. MENU on the Mini reads and removes messages from the node inbox.")
        while True:
            try:
                if await asyncio.wait_for(self.commands.get(), 5) == "G":
                    break
            except TimeoutError:
                await self.display(".")
        print("Chat active. Press Ctrl-C to disconnect.")
        while self.node.is_connected and self.mini.is_connected:
            self.wake.clear()
            if not self.commands.empty():
                line = self.commands.get_nowait()
                tx = outgoing(line, peers, channels, int(time.time()))
                ok = False
                if tx:
                    result = await self.request(tx, 1, 6 if tx[0] == 2 else 0)
                    ok = result[0] != 1
                await self.display("S" if ok else "E")
            if not self.mini.is_connected:
                break
            frame = await self.request(b"\x0a", 7, 8, 10, 16, 17, 27)
            if frame[0] == 10:
                await self.display(".")
                if self.commands.empty():
                    try:
                        await asyncio.wait_for(self.wake.wait(), 5)
                    except TimeoutError:
                        pass
            elif (line := message(frame)):
                if line.startswith("C"):
                    channels.add(line[1:3])
                await self.display(line)
            else:
                print("Skipped a non-text or unsupported inbox item.", file=sys.stderr)


async def main(args):
    from bleak import BleakClient, BleakScanner
    print("Pair the Mini in Open Bluetooth settings first, then open MESHCORE.")
    print("Searching for Bluetooth devices...")
    devices = await BleakScanner.discover(timeout=8)
    if not args.mini or not args.node:
        for i, device in enumerate(devices, 1):
            print(f"{i:2}  {device.address}  {ascii(device.name)}")

    def choose(address, label):
        if not address:
            index = int(input(f"{label} number > "))
            if 1 <= index <= len(devices):
                return devices[index-1]
        else:
            for device in devices:
                if device.address.lower() == address.lower():
                    return device
        raise ValueError(f"{label} missing. Open MESHCORE, disconnect phone and retry.")

    node = choose(args.node, "MeshCore companion")
    mini = choose(args.mini, "UV-5R Mini")
    if mini.address == node.address:
        raise ValueError("Select two different devices.")
    print("Pair the companion using your computer's Bluetooth prompt.")
    async with BleakClient(node, pair=True, timeout=75) as companion:
        print("Connecting to the paired Mini...")
        async with BleakClient(mini, pair=True, timeout=55) as radio:
            await Bridge(radio, companion).run()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--node", help="MeshCore BLE address")
    parser.add_argument("--mini", help="Mini BLE address")
    try:
        asyncio.run(main(parser.parse_args()))
    except KeyboardInterrupt:
        pass
    except TimeoutError:
        sys.exit("Timed out. Check pairing, open MESHCORE and restart the bridge.")
    except Exception as exc:
        sys.exit(f"Bridge stopped. {exc}")
