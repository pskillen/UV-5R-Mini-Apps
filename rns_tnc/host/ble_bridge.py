#!/usr/bin/env python3
"""Bridge the UV-5R Mini RNS TNC BLE serial link (Nordic UART Service) to TCP.

The radio app "RNS TNC" has two host links: the programming cable and a
Bluetooth LE serial link. Press 4 until the title shows BLE (4 swaps CABLE
and BLE); it then advertises the Nordic UART Service over the radio's BLE
controller (bt/bt.h: 20-byte notifications, ATT MTU 23). Pair the PC once
with the radio first (MENU -> BLUETOOTH -> BLUETOOTH ON, or BT SERIAL's 5;
type the six digits shown on the radio). Only paired hosts are accepted by the
default firmware (ENABLE_BT_PAIRED_ONLY=1).

On the PC (needs bleak: pip install bleak):

    python3 ble_bridge.py                    # finds the radio by the NUS UUID
    python3 ble_bridge.py --scan             # list radios with the NUS UUID
    python3 ble_bridge.py --address AA:BB:CC:DD:EE:FF

It listens on 127.0.0.1:5005 and turns the BLE link into a TCP byte stream.
In the Reticulum config (config-snippet.rns) use:

    port = socket://127.0.0.1:5005

tnc_probe.py accepts the same port. One TCP client at a time; when it leaves
the BLE link stays up for the next one. This is the same pattern as the
firmware's tools/ble_serial.py, written for this app's host folder.
"""

import argparse
import asyncio
import signal
import sys

NUS = "6e400001-b5a3-f393-e0a9-e50e24dcca9e"
RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e"   # PC writes -> radio
TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e"   # radio notifies -> PC
CHUNK = 20                                      # GATT_MTU 23 - 3


def need_bleak():
    try:
        import bleak  # noqa: F401
    except ImportError:
        sys.exit("needs the bleak package: pip install bleak")


async def scan(timeout):
    from bleak import BleakScanner
    found = await BleakScanner.discover(timeout=timeout, return_adv=True)
    for dev, adv in found.values():
        if NUS in [u.lower() for u in adv.service_uuids] or (dev.name or "").startswith("UV5R"):
            print(f"{dev.address}  {adv.rssi:4d} dBm  {dev.name or '?'}")


async def find(args):
    from bleak import BleakScanner
    if args.address:
        return args.address
    print("looking for", args.name or "a radio", "...")
    dev = await BleakScanner.find_device_by_filter(
        lambda d, a: d.name == args.name if args.name else NUS in [u.lower() for u in a.service_uuids],
        timeout=args.timeout)
    if not dev:
        sys.exit(f"{args.name or 'the radio'} not found: is RNS TNC open in BLE mode?")
    return dev


async def run(args):
    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            loop.add_signal_handler(sig, stop.set)
        except (NotImplementedError, RuntimeError):
            pass
    from bleak import BleakClient
    target = await find(args)
    incoming = asyncio.Queue()
    writer_box = {}

    def on_notify(_, data: bytearray):
        incoming.put_nowait(bytes(data))

    client = BleakClient(target)
    await client.connect()
    pump = server = None
    try:
        print(f"connected to {client.address}")
        await client.start_notify(TX, on_notify)

        async def pump_out():
            while True:
                data = await incoming.get()
                w = writer_box.get("w")
                if w is not None:
                    try:
                        w.write(data)
                        await w.drain()
                    except Exception:
                        pass
                if args.verbose:
                    print("radio>", data.hex())

        async def handle(reader, writer):
            if writer_box.get("w") is not None:
                writer.close()
                return
            writer_box["w"] = writer
            print("client connected")
            try:
                while True:
                    data = await reader.read(256)
                    if not data:
                        break
                    if args.verbose:
                        print("pc>   ", data.hex())
                    for i in range(0, len(data), CHUNK):
                        await client.write_gatt_char(RX, data[i:i + CHUNK], response=False)
            except Exception as e:
                if args.verbose:
                    print("client error:", e)
            finally:
                writer_box.pop("w", None)
                writer.close()
                print("client gone")

        server = await asyncio.start_server(handle, args.host, args.port)
        print(f"listening on {args.host}:{args.port}  "
              f"(RNS port: socket://{args.host}:{args.port})")
        pump = asyncio.create_task(pump_out())
        while client.is_connected and not stop.is_set():
            await asyncio.sleep(0.5)
        if stop.is_set():
            print("stopping")
        else:
            print("radio disconnected")
    finally:
        if pump is not None:
            pump.cancel()
        if server is not None:
            server.close()
        try:
            await asyncio.wait_for(client.disconnect(), 2.0)
        except Exception:
            pass

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--name", default="", help="the radio's BLE name, if there are several")
    ap.add_argument("--address", help="connect to this BLE address instead of searching")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5005)
    ap.add_argument("--timeout", type=float, default=20.0, help="seconds to search")
    ap.add_argument("--scan", action="store_true", help="list radios with the NUS service, then stop")
    ap.add_argument("-v", "--verbose", action="store_true", help="print the bytes both ways")
    args = ap.parse_args()
    need_bleak()
    try:
        asyncio.run(scan(args.timeout) if args.scan else run(args))
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
