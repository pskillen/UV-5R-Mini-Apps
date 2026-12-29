# Direct pairing with an Open UV-5R Mini

The experimental Open firmware branch `feat/ble-central-pairing` exposes a versioned feature for one outgoing raw BLE link. The firmware owns the Security Manager and link keys. Apps keep service discovery, their protocol and the screen layout. [central.h](central.h) contains the compatibility declarations for the Apps page.

1. Get the feature with `BLE_Central()`. If it is missing, offer the computer bridge.
2. Connect and call `api->pair(handle, UINT32_MAX)`. Poll `api->status(handle)`.
3. At `BLE_CENTRAL_PIN`, ask for the six-digit code. Pass its numeric value to `api->pair(handle, value)`. Clear the keypad buffer.
4. Start GATT only at `BLE_CENTRAL_SECURE`. Stop on loss of encryption, error or timeout. Disconnect to cancel.

The system supports LE legacy passkey pairing and LE Secure Connections passkey entry. It requests an authenticated session with no key distribution. A peer that insists on a saved bond may refuse. The app never falls back to an unauthenticated connection.

## Hardware checks

The [nRF52 companion](https://github.com/meshcore-dev/MeshCore/blob/main/src/helpers/nrf52/SerialBLEInterface.cpp) uses encrypted UART characteristics. With a T1000-E, first check rejection of a wrong PIN, then enter the configured PIN and check the node identity and contact count. Press EXIT before fetching any messages. Repeat after reconnecting. Only use a disposable inbox for the next test because fetching messages consumes them. Confirm delivery on a second node.

The simulators exercise the firmware and app separately. Controller timing, the address on air, the negotiated MTU and notification boundaries still need a real Mini and companion.
