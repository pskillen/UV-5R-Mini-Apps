# MESHCORE 0.3

Use your Mini's keypad and screen with a MeshCore Companion Bluetooth node. Connect directly on a system with the optional BLE central pairing feature, or use [bridge.py](bridge.py) on a computer. The bridge can see messages; use a trusted computer. Neither path sends settings commands.

**Reading drains the companion inbox.** Messages fetched here may no longer appear in your phone app. The Mini keeps the latest 24 texts across all conversations in RAM until you close the app. Unsupported items such as data packets are also removed from the queue and skipped. Read anything important on your phone first.

![Six screens captured from the Mini LCD simulator with a test companion](screens.png)

## Direct connection

1. Install MESHCORE on a Bluetooth-enabled Open build that includes the BLE central pairing feature. Direct pairing is experimental and needs hardware validation; older builds open the PC bridge screen instead.
2. Run Companion Bluetooth on the T1000-E and disconnect any phone or other client. Open MESHCORE, select **DIRECT BLE**, then select the advertised companion with UP/DOWN and MENU.
3. When prompted, enter the node's six-digit PIN, including leading zeros. **\*** deletes a digit, **MENU** submits and **EXIT** cancels. The PIN is kept only for this session and is cleared on submission or exit. The app requires a secure link before accessing the node.
4. Check the node and contact count. **EXIT** stops without reading the inbox; **MENU** drains it and opens channel 0. The node's clock supplies outgoing message timestamps.

Once you approve the inbox, the Mini listens for message alerts. **9** in a chat checks the inbox manually. If the node acknowledges the Bluetooth write but the reply is late, **INBOX LATE** keeps the session open. A delayed message can still arrive.

If the link drops, note the error and any **HCI** code. **MENU** retries the same device and keeps up to 24 messages if the node reports the same full public key. Confirm the inbox again to continue. **9** on the error screen starts a fresh scan and clears history. Firmware with [persistent bonding](../README.md) can reconnect to a remembered node without a fresh PIN. Older firmware asks again. The Mini never automatically resends an unconfirmed text.

If pairing fails, check the PIN and disconnect other clients. If the app reports an unsupported system, use the PC bridge or update to a build with central pairing. Direct BLE requires an MTU of at least 150 for contact sync and 179 to read the inbox. The higher threshold accommodates a full 176-byte companion frame in one notification and avoids dequeuing messages that could be fragmented ambiguously. When a notification fills the negotiated MTU, the app waits up to 200 ms for a continuation before processing it, except for fixed-length contact records. Nordic UART carries no frame lengths, so unusually delayed or interleaved fragments cannot always be distinguished from separate messages. PIN entry has worked on a Mini with a T1000-E. Reconnection and long sessions still need hardware testing.

## PC bridge

1. Check that the tracker runs **Companion Bluetooth** firmware. Disconnect any phone or other client. Leave the PIN enabled. [Seeed's guide](https://wiki.seeedstudio.com/sensecap_t1000_e_meshcore/) gives the default as 123456 if you haven't changed it. Enter it only at the computer's Bluetooth pairing prompt.
2. Install **MESHCORE** from the [mesh apps folder](../README.md) on Bluetooth-enabled Open UV-5R Mini 1.0.18 or later. Close any remote control or programming connection.
3. Pair the Mini with your computer once. On current Open builds, turn **MENU → BLUETOOTH → BLUETOOTH** on, add the radio in the computer's Bluetooth settings and enter the code shown on the Mini. Turn the persistent Bluetooth switch off again so the app can use the link. On older systems you can pair in **BT SERIAL** with **5**, then exit BT SERIAL. Keep the pairing saved.
4. Open **MENU → BLUETOOTH → MESHCORE** on the Mini and select **PC BRIDGE** if offered. Run the command below from this checkout on a computer with [uv](https://docs.astral.sh/uv/) and Bluetooth LE. You can also download [just the script](https://raw.githubusercontent.com/pskillen/UV-5R-Mini-Apps/mesh-clients/mesh-apps/meshcore/bridge.py) and run it with `uv run bridge.py` in its directory.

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
| **9** | In a direct BLE chat, check the inbox. On the error screen, clear history and scan again. |
| **UP/DOWN**, **4** | Browse history and switch halves of a long message. |
| **EXIT** | Cancel, go back or close the app from a chat. Stop the bridge with Ctrl-C. |

The direct client loads up to 64 chat contacts in the order supplied by the node; the bridge orders them by most recent advert. Both ignore repeaters and prevent sending to ambiguous six-byte prefixes. Messages from unlisted contacts are read-only. Reconnect to refresh contacts. Incoming text is limited to 237 display characters. Unsupported characters become question marks. **NODE ACCEPTED** confirms a reply from your companion. Only the recipient can confirm delivery in this version. **SEND UNKNOWN** means the connection failed before confirmation.

## Development

The [MeshCore companion protocol](https://github.com/meshcore-dev/MeshCore/blob/main/docs/companion_protocol.md) uses one BLE write per command and notifications for responses. Direct mode discovers Nordic UART, authenticates through the optional system feature, then reads node info and contacts. The PC bridge uses Open's serial service with one acknowledged record at a time. [direct-pairing.md](direct-pairing.md) records the earlier proposal and hardware questions.

Run `python3 mesh-apps/meshcore/tests/test_direct.py` for the simulated raw controller and `python3 mesh-apps/meshcore/tests/test_meshcore.py` for the PC bridge with Open-UV5R-Mini next to this checkout, or set UV5R_FW to its path. The tests drive the C app in the host LCD harness with sanitizers and simulated companions. The direct test covers pairing, discovery, inbox confirmation, channel and direct sends, exact-MTU and split notifications, and security loss. Set MESHCORE_SCREENS to an existing directory for screen captures. Hardware testing is still needed.
