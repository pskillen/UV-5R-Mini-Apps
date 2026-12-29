# Bluetooth clients for Open UV-5R Mini

In Chrome or Edge, open the [Apps page](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps). Add this exact folder link as an app repository.

```
https://github.com/pskillen/UV-5R-Mini-Apps/tree/mesh-clients/mesh-apps
```

Connect the Mini, choose the app and confirm installation on the radio. Use a Bluetooth-enabled Open UV-5R Mini system, version 1.0.18 or newer. These apps are experimental and have only been tested in simulation.

- [MESHCORE](meshcore) uses a [local Bluetooth bridge](meshcore/bridge.py) on a computer paired to both the Mini and a MeshCore companion. Read the [inbox warning and setup instructions](meshcore/README.md) first.
- [MESHTASTIC](meshtastic) connects to a Meshtastic test node set to NO_PIN. Restore PIN protection after testing.

Based on [UV-5R-Mini-Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps). See the [licence](../LICENSE.md).
