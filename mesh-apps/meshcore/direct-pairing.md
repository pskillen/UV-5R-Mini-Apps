# Proposal for Open UV-5R Mini · BLE central pairing

**One optional system feature, two app calls.** A Mini app that already connects to a BLE peripheral would be able to ask the firmware to authenticate that link. The firmware would own pairing state and keys. Apps would keep their own service discovery, protocol and UI. This is a design proposal for upstream discussion. Neither the firmware nor the installed app implements this direct path yet.

## Proposed API

Use the existing [versioned feature mechanism](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/7364207e6e64411751abee1caeaeb72138fb2dc9/src/module/feature.h). A missing feature means the app should explain that direct pairing needs a newer build.

| Proposed call | Contract |
| --- | --- |
| `pair(handle, passkey)` | Begin authenticated passkey entry on a live BLE central connection owned by the calling app. The app collects six digits locally. Reject invalid handles and concurrent attempts. Return immediately. |
| `status(handle)` | Report idle, pairing, authenticated and encrypted, or failed with a reason. Report success only after the controller confirms encryption and the peer has met the requested authentication level. |

The existing disconnect call cancels the attempt. Erase temporary material on failure, timeout, disconnect and app exit. Clear status before handle reuse. No silent fallback to unauthenticated pairing. Keep passkeys and link keys out of logs. Start with session pairing only if supported by the peer. Bond storage and forgetting a peer need a separate design if required.

## Firmware work behind those calls

1. Open already gives apps [scanning, connection, ACL and event access](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/7364207e6e64411751abee1caeaeb72138fb2dc9/src/bt/bt.h). Its [Security Manager](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/7364207e6e64411751abee1caeaeb72138fb2dc9/src/bt/smp.h) currently handles legacy pairing as a peripheral. Add the initiator role with keypad input in its own connection context. Preserve the phone's responder state.
2. In the [controller integration](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/7364207e6e64411751abee1caeaeb72138fb2dc9/src/platform/jl_sdk/bt_le.c), retain the actual address types and addresses at connection time. Route pairing traffic and encryption events for the selected handle before forwarding to raw app callbacks. Preserve other links, ATT packets, flow control and disconnect notifications. The local SDK archive exports `ll_hci_start_encryption`. Verify its calling convention and behaviour on hardware before relying on it.
3. Measure firmware size and RAM on a Bluetooth build. Keep the feature optional on builds without controller support. Include a small example app with no mesh-specific code in the firmware.

## First hardware decision

The [nRF52 companion](https://github.com/meshcore-dev/MeshCore/blob/main/src/helpers/nrf52/SerialBLEInterface.cpp) requires authenticated encryption for both UART characteristics. Test a Seeed T1000-E running Companion Bluetooth with a correct passkey and confirm an encrypted exchange of the read-only app-start command. Check whether it permits authenticated legacy pairing and a fresh session after reconnect. If it requires LE Secure Connections, the existing legacy implementation is insufficient. Estimate that work separately before committing to scope.

Verify wrong PIN, timeout, peer disconnect, handle reuse, unavailable feature, reconnect and coexistence with a paired phone. Test the state transitions in the host harness and validate the controller path on a real Mini. The MeshCore app will still need its own direct BLE transport and native companion-protocol handling to replace bridge.py.
