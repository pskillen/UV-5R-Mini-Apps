# Bluetooth clients for Open UV-5R Mini

In Chrome or Edge, open the [Apps page](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps). Add this exact folder link as an app repository.

```
https://github.com/pskillen/UV-5R-Mini-Apps/tree/mesh-clients/mesh-apps
```

Connect the Mini, choose the app and confirm installation on the radio. Use a Bluetooth-enabled Open UV-5R Mini system, version 1.0.18 or newer. Both apps are experimental. PIN entry has worked on a Mini with a MeshCore T1000-E. Long sessions and reconnects still need hardware testing.

**Installing an app does not add Bluetooth pairing to the system.** Both clients can use a six-digit passkey on an experimental Open build with BLE central pairing enabled. Enter the configured PIN for a screenless node or the current code on a node with a display. Each new connection requires the PIN again.

| App | With central pairing | Earlier Bluetooth builds |
| --- | --- | --- |
| [MESHCORE](meshcore) | Select DIRECT BLE or PC BRIDGE | [PC bridge](meshcore/bridge.py) |
| [MESHTASTIC](meshtastic) | Select PIN or NO_PIN | NO_PIN on a test node |

**MeshCore removes fetched messages from the companion inbox.** Read important messages on your phone first. You can check the node identity and contact count and press EXIT before reading the inbox. See [MeshCore setup](meshcore/README.md).

Based on [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps). See the [licence](../LICENSE.md).
