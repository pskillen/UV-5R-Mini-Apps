# MESHTASTIC 0.5

MESHTASTIC turns an Open UV-5R Mini into a keypad and screen for a nearby Meshtastic node. The node handles LoRa. You can put your phone away once the node is set up.

**Experimental.** The app has exchanged messages with a simulated node on a PC. A real Mini and two Meshtastic nodes are still needed to verify the Bluetooth link and the radio path.

![MESHTASTIC on the simulated Mini LCD, from scanning to checking the peer list](screens.png)

## Prepare a test node

Use a spare node with a test channel and no sensitive settings or messages. Configure Bluetooth in the [Meshtastic Bluetooth settings](https://meshtastic.org/docs/configuration/radio/bluetooth/). Fixed and random PIN modes require a Mini system with the BLE central pairing feature. NO_PIN also works on older supported systems, but anyone nearby may be able to connect and read or change the node's settings. Disconnect the phone from this node.

Channel 0 is a broadcast. A DM goes to one node ID. Check the full ID on the compose screen, especially if two peers share a name. The node handles mesh encryption. A DM label only describes addressing. It does not guarantee privacy, particularly with NO_PIN enabled.

The app accepts direct texts addressed to the connected node and broadcasts on channel 0. It ignores other channels and never changes node settings.

## Install and connect

If you installed the earlier **MESH** prototype, the Mini sees **MESHTASTIC** as a separate app. Use **MESHTASTIC** for this version.

1. Add the [mesh apps folder](../README.md) to the Apps page and choose MESHTASTIC. For a local build, open [Make an app](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#make). Use **Open files** to select the single `meshtastic.app.txt` export or select `meshtastic.c`, `meshtastic.h`, `central.h`, `protocol.c`, `link.c` and `manifest.json` together.
2. For a local build, choose **Build**. With the Mini connected, choose **Install**. The Mini needs an Open UV-5R Mini system with Bluetooth, version 1.0.18 or later. Build with the older system SDK for NO_PIN support on 1.0.18; a build made with a newer SDK may require a newer system.
3. On the Mini, open **MENU → BLUETOOTH → MESHTASTIC**. UP and DOWN select among up to six discovered nodes. The four hex digits are the end of the Bluetooth address. Press **MENU**, choose **NO_PIN** or **PIN** to match the node, then press **MENU** to connect. **9** refreshes the scan.
4. Wait for **MESHTASTIC CH 0**. The node may send a large list of peers first. For PIN mode, enter the six digits when prompted, including leading zeros. **\*** deletes and **MENU** submits. Keep choosing **PIN** after pairing. A Mini with [persistent bonding](../README.md) can reconnect without asking for the code again. If pairing is unavailable, update the Mini system or select NO_PIN only when the node uses it. If no node appears, check Bluetooth is enabled and disconnect any other client.

## Keys

| Key | Action |
| --- | --- |
| **0** | Open Chats. UP and DOWN choose the primary channel or a recent DM. A star marks unread messages. **MENU** opens the newest message. **EXIT** returns to where you were reading. |
| **1** or **MENU** | Write to the open conversation. Check the broadcast label or DM recipient. Tap number keys for letters, **#** for digits and **\*** to delete. **MENU** sends and **EXIT** cancels. |
| **UP / DOWN** | Read older or newer messages. **4** switches halves on long messages. |
| **2** | View up to 32 peers ordered by last heard. Use UP and DOWN to pick a peer, MENU to open its DM conversation, then **1** to write. The list order stays fixed until you reopen it. Times are DD/MM HH:MM UTC from the node. Dashes mean unknown. Saved peers may be offline. |
| **3** | View the connected node's name, node ID and Bluetooth packet size (MTU). Press **9** here to disconnect and scan again. |
| **EXIT** | Go back, or close the app from chat or scan. Closing or rescanning clears the session. |

MESHTASTIC keeps the last 12 messages while open. It displays up to 237 incoming bytes and accepts up to 60 typed characters. The composer shows the destination and a lower limit if the Bluetooth link needs it. Characters outside printable ASCII appear as question marks. There is no background listener.

## Check both directions

Use a second Meshtastic node on the same primary channel and LoRa settings. Keep it connected to its own client.

1. Send a short, distinctive broadcast from the second node. Check the Mini shows the text and sender. Press **2** and check the sender appears, then **EXIT**.
2. Send a different broadcast from the Mini. **WROTE TO NODE** means the local Bluetooth write succeeded. Verify receipt on the second node to confirm delivery over LoRa.
3. Press **2**, select the second node and press **MENU**. Type a DM with **1**. Check the node ID, send and verify it arrives in the second node’s direct chat. Reply there, then check **0** on the Mini. The two messages should be in the DM thread and absent from channel 0.
4. Press **3**, then **9**, reconnect and repeat. If the link drops, **MENU** starts a fresh scan. **SEND UNKNOWN** means the write was unconfirmed. Check the other node before resending.
5. Record the Mini system version, node model and firmware, and the exact screen or failure stage.

## Development

Run `python3 mesh-apps/meshtastic/tests/test_meshtastic.py` with [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) next to this repository, or set `UV5R_FW` to that checkout. The test builds the app with GCC, AddressSanitizer and UndefinedBehaviorSanitizer, and drives the firmware's simulated Bluetooth controller and LCD. Set `MESHTASTIC_SCREENS` to an existing directory to save the screens.

The app uses the [Meshtastic client API](https://meshtastic.org/docs/development/device/client-api/) and a small decoder for the [mesh.proto](https://github.com/meshtastic/protobufs/blob/master/meshtastic/mesh.proto) fields it needs. The raw Bluetooth interface follows BITCHAT in [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps). See the [repository licence](../../LICENSE.md).
