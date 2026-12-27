# TNC BLE

A KISS TNC app for the UV-5R Mini on [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) firmware.
Phone APRS apps connect to it over Bluetooth LE; a PC (or Reticulum) can use the programming cable instead.

A fork of [RNS TNC](../rns_tnc/) 0.4 by @elpiters666.

## Install

On the [Apps page](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps), with the radio on the cable:
Install on the TNC BLE card (Bluetooth).

## Use with aprs.fi (iOS)

1. On the radio: MENU › APPS › TNC BLE. Press **4** until the title shows **APRS**.
2. Check the second line says **RX 1200/2200** (press **\*** if it says 2400).
3. In aprs.fi: More › TNC & DSP Modem › connect to **UV5R TNC**. No pairing needed.

Packets the radio hears appear in aprs.fi; beacons and messages from aprs.fi go out on the radio's current channel
(set it to your APRS frequency, e.g. 144.390 in the US).

## Keys

| Key | What |
| --- | --- |
| 4 | host link: CABLE (KISS on the programming cable, 115200 8N1) › BLE (Nordic UART, pair once with BLUETOOTH ON) › APRS (KISS TNC service for phone APRS apps) |
| \* | 1200/2200 (Bell 202, APRS) or 1200/2400 |
| 5 | send KISS READY to the host |
| 0 | reset the counters |
| EXIT | leave |

## Receive

The BK4819's own FSK modem misses most APRS packets at its stock settings: it syncs on noise and its bit clock then
runs at a random phase. This app runs the chip at 2 samples per bit with long capture windows and decodes both sample
streams itself (NRZI, HDLC, FCS), and repairs FX.25 frames (Reed-Solomon) from senders that use FX.25 (direwolf FX25TX).
Measured on an NRFB V0.05: 9 of 10 test frames from a strong local FX.25 station reached aprs.fi; plain AX.25 senders do
less well (about 6 of 10). Details: [Open-UV5R-Mini #164](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/issues/164).

## Licence

This repository's [licence](../LICENSE.md).
