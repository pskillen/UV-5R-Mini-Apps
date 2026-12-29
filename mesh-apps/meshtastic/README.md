# MESHTASTIC 0.2

MESHTASTIC turns an Open UV-5R Mini into a keypad and screen for a nearby Meshtastic node. The node handles LoRa. You can put your phone away once the node is set up.

**Experimental.** The app has exchanged messages with a simulated node on a PC. A real Mini and two Meshtastic nodes are still needed to verify the Bluetooth link and the radio path.

![MESHTASTIC on the simulated Mini LCD, from scanning to checking the peer list](screens.png)

## Prepare a test node

Use a spare node with a test channel and no sensitive settings or messages. Set Bluetooth to **NO_PIN** temporarily in the [Meshtastic Bluetooth settings](https://meshtastic.org/docs/configuration/radio/bluetooth/). Anyone nearby may be able to connect and read or change the node's settings. Disconnect the phone from this node. Restore PIN protection after testing.

MESHTASTIC uses the primary channel, index 0. Every message you send is a broadcast. The app ignores direct messages and other channels. It never changes the node's settings.

## Install and connect

If you installed the earlier **MESH** prototype, the Mini sees **MESHTASTIC** as a separate app. Use **MESHTASTIC** for this version.

1. Open [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make). Use **Open files** to select the single `meshtastic.app.txt` export or select `meshtastic.c`, `meshtastic.h`, `protocol.c`, `link.c` and `manifest.json` together.
2. Choose **Build**. With the Mini connected, choose **Install**. The Mini needs an Open UV-5R Mini system with Bluetooth, version 1.0.18 or later.
3. On the Mini, open **MENU → BLUETOOTH → MESHTASTIC**. UP and DOWN select among up to six discovered nodes. The four hex digits are the end of the Bluetooth address. Press **MENU** to connect. **9** refreshes the scan.
4. Wait for **MESHTASTIC CH 0**. The node may send a large list of peers first. If you see **PIN REQUIRED**, check the test node's Bluetooth mode. If no node appears, check Bluetooth is enabled and disconnect any other client.

## Keys

| Key | Action |
| --- | --- |
| **0** | Open Chats. The primary channel shows its configured name (or PRIMARY) and latest message. **MENU** opens the newest message. **EXIT** returns to where you were reading. |
| **1** or **MENU** | Write a channel 0 broadcast. Tap number keys for letters, **#** for digits and **\*** to delete. **MENU** sends and **EXIT** cancels. |
| **UP / DOWN** | Read older or newer messages. **4** switches halves on long messages. |
| **2** | View up to 32 peers ordered by last heard. UP and DOWN change pages. Times are DD/MM HH:MM UTC from the node. Dashes mean unknown. Saved peers may be offline. |
| **3** | View the connected node's name, node ID and Bluetooth packet size (MTU). Press **9** here to disconnect and scan again. |
| **EXIT** | Go back, or close the app from chat or scan. Closing or rescanning clears the session. |

MESHTASTIC keeps the last 12 messages while open. It displays up to 237 incoming bytes and accepts up to 60 typed characters. The composer shows the channel name and a lower limit if the Bluetooth link needs it. Characters outside printable ASCII appear as question marks. There is no background listener.

## Check both directions

Use a second Meshtastic node on the same primary channel and LoRa settings. Keep it connected to its own client.

1. Send a short, distinctive broadcast from the second node. Check the Mini shows the text and sender. Press **2** and check the sender appears, then **EXIT**.
2. Send a different broadcast from the Mini. **WROTE TO NODE** means the local Bluetooth write succeeded. Verify receipt on the second node to confirm delivery over LoRa.
3. Press **3**, then **9**, reconnect and repeat. If the link drops, **MENU** starts a fresh scan. **SEND UNKNOWN** means the write was unconfirmed. Check the other node before resending.
4. Record the Mini system version, node model and firmware, and the exact screen or failure stage. Restore PIN protection.

## Development

Run `python3 mesh-apps/meshtastic/tests/test_meshtastic.py` with [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) next to this repository, or set `UV5R_FW` to that checkout. The test builds the app with GCC, AddressSanitizer and UndefinedBehaviorSanitizer, and drives the firmware's simulated Bluetooth controller and LCD. Set `MESHTASTIC_SCREENS` to an existing directory to save the screens.

The app uses the [Meshtastic client API](https://meshtastic.org/docs/development/device/client-api/) and a small decoder for the [mesh.proto](https://github.com/meshtastic/protobufs/blob/master/meshtastic/mesh.proto) fields it needs. The raw Bluetooth interface follows BITCHAT in [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps). See the [repository licence](../../LICENSE.md).
