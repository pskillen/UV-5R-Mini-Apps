# MESHCORE 0.1

Use your Mini's keypad and screen with a MeshCore Companion Bluetooth node. This proof of concept needs a computer with Bluetooth running [bridge.py](bridge.py) while you chat. The computer pairs with both devices and can see the messages. Use a trusted computer. The bridge runs locally, keeps no chat log and sends no settings commands.

**Reading drains the companion inbox.** Messages fetched here may no longer appear in your phone app. The Mini keeps the latest 24 texts across all conversations in RAM until you close the app. Unsupported items such as data packets are also removed from the queue and skipped. Read anything important on your phone first.

![Six screens captured from the Mini LCD simulator with a test companion](screens.png)

## Try it with a Seeed T1000-E

1. Check that the tracker runs **Companion Bluetooth** firmware. Disconnect any phone or other client. Leave the PIN enabled. [Seeed's guide](https://wiki.seeedstudio.com/sensecap_t1000_e_meshcore/) gives the default as 123456 if you haven't changed it. Enter it only at the computer's Bluetooth pairing prompt.
2. Install **MESHCORE** from the [mesh apps folder](../README.md) on Bluetooth-enabled Open UV-5R Mini 1.0.18 or later. Close any remote control or programming connection.
3. Pair the Mini with your computer once. On current Open builds, turn **MENU → BLUETOOTH → BLUETOOTH** on, add the radio in the computer's Bluetooth settings and enter the code shown on the Mini. Turn the persistent Bluetooth switch off again so the app can use the link. On older systems you can pair in **BT SERIAL** with **5**, then exit BT SERIAL. Keep the pairing saved.
4. Open **MENU → BLUETOOTH → MESHCORE** on the Mini. Run the command below from this checkout on a computer with [uv](https://docs.astral.sh/uv/) and Bluetooth LE. You can also download [just the script](https://raw.githubusercontent.com/pskillen/UV-5R-Mini-Apps/mesh-clients/mesh-apps/meshcore/bridge.py) and run it with `uv run bridge.py` in its directory.

   ```sh
   uv run mesh-apps/meshcore/bridge.py
   ```

5. Select the tracker first and the Mini second by number. Approve the computer's pairing prompt for the tracker. The adapter must support two simultaneous BLE connections. To select known addresses, add `--node ADDRESS --mini ADDRESS`.
6. Check the tracker name, public key prefix and contact count. **EXIT** stops here without reading the inbox. **MENU** starts fetching messages and opens channel 0. For a single-node check you can stop at the confirmation screen. To verify LoRa delivery, exchange distinctive texts with another MeshCore user.

If a connection fails, close the app, stop the bridge with Ctrl-C, disconnect other clients and retry. The bridge doesn't retry sends. A Bluetooth stack that truncates the companion's large notifications will fail the node or contact check.

## Keys

| Key | Action |
| --- | --- |
| **0** | Choose channel 0, another channel with recent traffic or a recent DM. Stars count unread texts. UP/DOWN and MENU open a conversation. |
| **1** or **MENU** | Write up to 60 printable characters to the open conversation. Check the channel number or all 12 hex digits of the recipient. Tap number keys for letters, **#** for digits, **\*** to delete. MENU sends. |
| **2** | Browse contacts. Times show last advertised DD/MM HH:MM UTC. Choose a peer with UP/DOWN and MENU, then press **1** to write. |
| **3** | Check the attached node and key prefix. |
| **UP/DOWN**, **4** | Browse history and switch halves of a long message. |
| **EXIT** | Cancel, go back or close the app from a chat. Stop the bridge with Ctrl-C. |

The bridge loads up to 64 chat contacts by most recent advert, ignoring repeaters and ambiguous six-byte prefixes. Messages from unlisted contacts are read-only. Reconnect to refresh contacts. Incoming text is limited to 237 display characters. Unsupported characters become question marks. **NODE ACCEPTED** confirms a reply from your companion. Only the recipient can confirm delivery in this version. **SEND UNKNOWN** means the connection failed before confirmation.

## Development

The [MeshCore companion protocol](https://github.com/meshcore-dev/MeshCore/blob/main/docs/companion_protocol.md) runs between the computer and tracker. Each command is one BLE write. The Mini uses Open's serial service, with 20-byte writes and one acknowledged record at a time. The [direct pairing proposal](direct-pairing.md) covers removing the computer.

Run `python3 mesh-apps/meshcore/tests/test_meshcore.py` with Open-UV5R-Mini next to this checkout, or set UV5R_FW to its path. The test drives the real C app in the host LCD harness with sanitizers, the Python bridge and a simulated companion. Set MESHCORE_SCREENS to an existing directory for screen captures. Hardware testing is still needed.
