# RNS TNC

A KISS modem app for Open-UV5R-Mini: a PC or phone runs
[Reticulum](https://reticulum.network) (Sideband, LXMF) and this app moves
its packets over AFSK on the air. Proposal and feasibility analysis:
[issue #16](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/issues/16).

```
PC / phone (RNS, Sideband)
      │  KISS over the programming cable (115200 8N1)
      │  or the radio's Bluetooth LE serial link (Nordic UART)
      ▼
UV-5R Mini: RNS TNC app ── CSMA, HDLC flags, NRZI, CRC-16 FCS
      ▼
BK4819: AFSK 1200/2200 out (tone generator), FSK modem in (app decoder)
      ▼
144-148 MHz
```

The radio only adds FCS + flags + NRZI + tones and reverses it on receive;
frames ride **raw** (no AX.25 header): the radio's AX.25 receiver validates
only HDLC framing, a minimum length (18 B) and the FCS — it does not parse
addresses (`radio/ax25.c`, `AX25_RxBit`). The host path is the bundled
`UV5RInterface` module: the stock `KISSInterface`/`AX25KISSInterface` cannot
be configured for this radio (their `HW_MTU = 564` is hardcoded with no `mtu`
config option, and each frame leaves in a single serial burst).

## Radio side

1. Build and install the app with the web builder ("Make an app"), or from
   the Apps page with the radio on the cable.
2. Tune the radio to your packet frequency (the app uses the current VFO).
3. Open **RNS TNC** from the apps menu. Connect the programming cable, or
   press `4` to switch the host link to **Bluetooth LE** (the setting is kept
   in appdata with the RX mode).
4. BLE once: pair the PC or phone with the radio — MENU → BLUETOOTH →
   BLUETOOTH ON (type the six-digit `CODE` shown on the main screen), or use
   BT SERIAL's `5` pairing mode. With the default firmware
   (`ENABLE_BT_PAIRED_ONLY=1`) only a paired host is accepted; after pairing
   it reconnects encrypted without the code. The app screen shows `BLE ...`
   while advertising (`PAIR: BLUETOOTH ON` on the status row), then `BLE OK`
   when the host is connected.

### Keys

| Key | Action |
|---|---|
| `4` | host link: programming cable ↔ Bluetooth LE (saved in appdata) |
| `*` | RX modem mode Bell 202 1200/2200 ↔ FFSK 1200/2400 (saved in appdata) |
| `5` | send KISS READY to the host by hand (resync a stalled host) |
| `0` | reset counters |
| `EXIT` | close the app (modem stops; BLE is stopped unless BLUETOOTH ON keeps the link) |

The screen title shows the link (`CABLE`, `BLE OK`, `BLE ...`, `NO BLE`,
`NO SER`, `NO LINK`) next to `RNS TNC`, the current VFO frequency and RX mode
(`144.390  RX 1200/2200`), the state (`IDLE` / `CSMA WAIT`) with RSSI, the
frame counters (`RX` from the air, `TX` transmitted, `IN` KISS frames accepted
from the host, `DRP` dropped, `DEN` TX denied, `WFAIL` host write failures on
cable or BLE), the KISS parameters (`TD/P/SL/T`), the BK4819 FSKRX
`SYNC`/`BAD` counters, the `FX25 FIX` count (bytes mended by the FX.25
Reed-Solomon decoder), and the Reticulum logo at the bottom right. In BLE wait
the status row says `PAIR: BLUETOOTH ON`. With the cable monitor open,
`!app stat` prints the full BK4819 FSKRX counters (`syncs done words frames
bad order`) and `!app raw` the last 32 FIFO words, for bench diagnostics.

## Receive

The BK4819's own FSK modem misses most Bell 202 frames at its stock settings:
it never syncs on the AX.25 preamble (it syncs on noise and its bit clock then
runs at a random phase), and its 250-byte window is short. This app runs the
chip at **2 samples per bit** (`REG_72 = 24778`) with ~2 kB capture windows
(`REG_5D` bits 7-5), syncs on the flags as they look at 2x (`0xFFFC`), and
decodes both sample streams itself (NRZI, HDLC, bit stuffing, FCS); the first
valid copy goes to the host. For **FX.25** senders an in-app Reed-Solomon
decoder repairs up to `(n-k)/2` bad bytes per block and feeds the mended frame
to its own decoder. 1200/2400 (mode 1) stays on the firmware's own decoder.
Details and measurements:
[Open-UV5R-Mini#164](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/issues/164).

On an NRFB V0.05 (firmware 1.0.26), with the same 1200/2200 waveform, this
decoder received 9 of 10 test frames from a strong local FX.25 station (about
6 of 10 from plain AX.25 senders), against about 2 of 110 with the stock
FSKRX mode 0. The frames used for that measurement were Bell 202 AX.25 test
frames; Reticulum frames travel the same HDLC/FCS path (raw, no AX.25 header),
and the decoder is independent of the transport (cable, BLE or anything that
receives the KISS stream). The decoder and FX.25 repair came from **TNC BLE
0.6** by KD8IAY (`@jpontius`) and are folded into RNS TNC.

The app also avoids drawing the screen while a transmission is being decoded
(a full redraw blocks ~80 ms and the FIFO overflows) and restarts a long
window only when the channel has been quiet, never mid-frame.

## Host side (in `host/`)

* `uv5r_interface.py` — Reticulum interface module. Save it as
  `~/.reticulum/interfaces/UV5RInterface.py` and add the snippet in
  `config-snippet.rns` under the top-level `[interfaces]` section (RNS loads
  it through its official external-interface
  mechanism: `type = UV5RInterface` → that file → its `interface_class`).
  It declares **MTU 224** (payload + 2 B FCS must fit the radio's RX modem
  FIFO, `FSKRX_LEN` = 250 B, with bit-stuffing headroom; RNS's absolute
  minimum MTU is 219) and `FIXED_MTU = True`, so RNS clamps link/resource
  traffic to 224 (without it, link requests signal RNS's global MTU 500);
  plain single-packet traffic is still sized by RNS's global MTU, so only
  frames up to 224 B fit on the air. It paces its serial writes (≤192 bytes per
  20 ms; the radio's serial ring is 256 bytes), and uses Reticulum's KISS READY
  flow control so exactly one frame is in flight. `id_callsign`/`id_interval`
  send a station ID beacon for ham licensing. On Android, subclass and
  override `_open_serial()` to plug in `usb-serial-for-android`.
* `ble_bridge.py` — PC bridge for the app's BLE option: connects to the radio's
  Nordic UART Service with `bleak` (`pip install bleak`) and exposes it as a
  TCP port (`127.0.0.1:5005`). Pair the PC once first (see "Radio side"),
  press `4` until the title shows `BLE`, then:

```
python3 ble_bridge.py --scan            # list radios with the NUS service
python3 ble_bridge.py                   # bridge localhost:5005
```

  In the RNS config use `port = socket://127.0.0.1:5005`; `UV5RInterface`
  opens it with `pyserial.serial_for_url` and the KISS/READY flow is the same.
  The BLE link carries 20-byte notifications (ATT MTU 23).
* `tnc_probe.py` — bench tool that speaks plain KISS without RNS: sets the TNC
  parameters, transmits an AX.25 UI test frame (the radio appends the FCS, so
  direwolf or another receiver can verify it), and prints everything received.
  It accepts a serial device or a pyserial URL (the BLE bridge):

```
python3 tnc_probe.py --port /dev/ttyUSB0 --call N0CALL-1 --repeat 5
python3 tnc_probe.py --port /dev/ttyUSB0 --listen-only
python3 tnc_probe.py --port socket://127.0.0.1:5005 --call N0CALL-1
```

## Why it is built like this

* **RAM only, no flash wear**: the KISS payload + FCS never exceeds 226 B
  because the host caps the MTU at 224, so frames live in RAM; the 1-byte
  appdata setting (RX mode + cable/BLE choice) is the only thing ever saved
  (on user action). Per-packet flash writes would exhaust a sector in
  hours-to-days — see the wear analysis in
  [UV-5R-Mini-Apps issue #16](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps/issues/16).
* **BLE option without firmware changes**: key `4` switches to the core's
  existing BLE serial service (`bt/bt.h`: `BT_Init`, `BT_Send`,
  `BT_IsConnected`; Nordic UART Service, same as BT SERIAL/BT CHIRP). The
  receive callback copies into a 256-byte app ring drained in the tick, so
  `BT_Send`/`BTLE_Tick` re-entry cannot corrupt the KISS parser. The app stays
  in the APPS section (no `APP_BT` flag); it calls `BT_Init(bt_rx)` every tick
  while BLE is selected, so it also keeps the handler if BLUETOOTH ON lends
  the link to the core monitor between ticks. Flow control is unchanged: one
  KISS frame in flight, the radio answers READY when it is on the air or
  dropped.
* **One frame in flight**: with flow control the host waits for READY after
  each frame; drops (busy/oversize) also answer READY, so the host can never
  deadlock against the radio.
* **~730 B of app RAM** (the receive decoder buffers live in the core's 16 KB
  scratch RAM via `SCRATCH_Get`), no malloc, all work per tick bounded (KISS
  drain capped per tick, CSMA deadline-based).
* **TX AFSK workaround for NRFB 1.0.26**: the app does not call
  `RADIO_SendAfsk`, because on NRFB (BK4819 `REG_00 = 0x4829`, firmware
  `v1.0.26`) `BK4819_TxMonitor(true)` writes `REG_48 = 0xB8A2` and that kills
  the tone modulation on the air (an unmodulated carrier). Instead it calls
  `RADIO_TxTone(17, false)` and keys the Bell 202 words on `REG_71`/`REG_72`
  itself with the same HDLC/NRZI bit stream, preamble/post flags, stuffing and
  pacing as `RADIO_SendAfsk`. Root cause and hardware evidence:
  [Open-UV5R-Mini#150 comment](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/issues/150#issuecomment-7887469467).
* **Receive decoder in the app**: the chip is used only as a 2x sampler with
  a long window; NRZI/HDLC/FCS decoding and FX.25 repair are in the app (see
  "Receive"). The firmware's own decoder stays for 1200/2400.

## Status and bench plan

Verified so far:

* `gcc -std=c11 -Wall -Wextra` clean against the firmware's own headers and
  host stubs (`tests/`, `tests/stubs/`, `src/`), on the current `main` and on
  `v1.0.22`.
* Built with the Apps page's wasm toolchain (site build of the app, shelf
  slot), static RAM well inside the 1536 B an app gets, no malloc.
* Host↔radio KISS round-trip simulation (`validation/kiss_simtest.py`) and
  the host interface with a fake serial port
  (`validation/uv5r_iface_simtest.py`) pass; the host interface loaded by real
  RNS 1.6.2 with two simulated nodes (224 B MTU negotiation, link, resource
  transfer) passes.
* **Hardware serial/KISS path** (UV-5R Mini NRFB, `/dev/ttyUSB0`): the four TNC
  parameter frames are accepted silently; a 24 B KISS frame gets `READY 0x01`
  after 0.81 s and a 224 B frame after 1.98 s; a 225 B frame is dropped with
  `READY` and not transmitted. Loaded by real RNS 1.6.2, `UV5RInterface`
  starts with MTU 224, and a 185 B announce is answered by `READY` 1.72 s
  later.
* **On-air AFSK TX** (UV-5R Mini NRFB: `kind=02`, `layout=04`, `api=000100D4`,
  firmware `v1.0.26-web-9269a36c-cbcbdbe`, BK4819 `REG_00 = 0x4829`): real
  Reticulum 1.6.2 packets (115/147/211/224 B) sent over KISS were captured
  with a HackRF and decoded AFSK bit-exact with valid FCS (**8/8**); a 47 B
  AX.25 UI frame was also decoded from the air with the NRFB workaround.
* **Hardware BLE serial link** (same NRFB unit, firmware 1.0.26): paired the
  PC once with BLUETOOTH ON; the app in BLE mode showed `BLE OK` when
  `ble_bridge.py` connected. Host→radio: `tnc_probe.py --port
  socket://127.0.0.1:5005` set the parameters and sent a 24 B frame; the
  app showed `IN 1`, `TX 1`, `WFAIL 0`, the host got `READY`, and a HackRF
  capture decoded the frame (`CQ > LU9XYZ-1`, info `BLE TEST`, FCS `0x1741`).
  Radio→host: a 38 B Bell 202 frame from the HackRF was delivered over BLE as
  complete KISS frames. Full 224 B frames over BLE: host→radio sent a
  worst-case 224 B payload (escaped 451 B) and a HackRF capture decoded the
  226 B air frame (payload + FCS); radio→host delivered an exact 224 B
  Reticulum announce frame.
* **App-side 1200/2200 receive decoder** (KD8IAY bench on an NRFB V0.05,
  firmware 1.0.26): the 2x-sampling decoder with FX.25 repair received 9 of 10
  test frames from a strong local FX.25 station (8/10 over cable, about 6/10
  from plain AX.25 senders), against about 2/110 with the stock FSKRX mode 0.
  Details: [Open-UV5R-Mini#164](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/issues/164).
* **Hardware RX with the RNS TNC 0.5 decoder** (UV-5R Mini NRFB, firmware
  `v1.0.26-web-9269a36c-cbcbdbe`, app build 7408 B CRC `0BAA2A90`): real
  Reticulum 1.6.2 frames (`rns_packets.json`) transmitted by a HackRF as Bell
  202 (1200/2200, 2 MS/s, 144.390 MHz) were decoded by the app and delivered
  over the cable as exact KISS payloads: `data-8B` (115 B, 45-flag preamble),
  `data-40B` (147 B, 45 flags), `data-104B` (211 B, 45 flags) and
  `announce-205B-MTU224` (224 B, both 45-flag and 8-flag preambles). The app
  needed 1-3 transmissions per frame at 20 dB TX gain on this bench; the
  previous firmware FSKRX decoded 0/10 of the 147 B 45-flag frames and could
  not fit 224 B with 45 flags in its 250-byte window. `1200/2400` stays on the
  firmware decoder and was not re-tested.
* **End to end in the firmware's own emulator**: the app's KISS/TX/MTU/CHIRP
  checks and the receive path (a frame injected at the BK4819's modem reaches
  the host) pass in the emulator (`validation/rns_tnc_emu.mjs`, updated for
  the `CABLE` link title).

**Not hardware-tested yet:** NRF (non-B) radios, firmware versions other than
1.0.26, and a full Reticulum link between two RF nodes on the same amateur
frequency. The app does not retune: it uses the current VFO, shown on the
screen. TX is gated by the radio's own checks (`RADIO_TxRefusal`/
`RADIO_StartTx` — band, TX lock, calibration, AM/USB, air band) and waits
40 ms of cable quiet before each frame; a CHIRP hello ends the serial session
at once and programming takes over.

## Notes for the maintainer

* The app-side 1200/2200 receive decoder (2x sampling, long windows, both
  sample streams) and the FX.25 Reed-Solomon repair are by KD8IAY
  (`@jpontius`), folded into RNS TNC.
* The 32x32 screen logo is a one-bit rendition of the Reticulum logo from
  `markqvist/Reticulum` (`docs/source/graphics/rns_logo_256.webp`), Copyright
  (c) 2016-2026 Mark Qvist, under the Reticulum License; attribution is also
  in the source comment next to `RNS_LOGO`.
* No `manifest.json` `id`: the app was never part of the firmware, so the page
  gives it one from 30 up.
* `system: 1.0.22` is the oldest system with the serial feature table
  (`SYS_FEATURE_SERIAL`), `RADIO_TxRefusal` and the FSKRX/scratch APIs the
  receive decoder uses in `modules.def`; the source compiles against those
  headers, and was bench-tested on firmware 1.0.26.
* BLE is an in-app option (key 4), not a second app: it uses the public
  `bt/bt.h` functions already in `modules.def` since 1.0.22, so no firmware
  change is needed. Pairing is deliberately left to the firmware's own
  BLUETOOTH ON / BT SERIAL flow: a third-party app's pairing mode would be
  closed by the core's passkey display (`bt_pair_tick` only exempts built-in
  BT SERIAL/BT CHIRP), so the app asks the user to pair once in the menu and
  reconnects encrypted afterwards.
* FX.25 layout follows direwolf (`FX25TX`); the Reed-Solomon decoder is a
  compact implementation of the standard decode algorithm (Karn), GF(256)
  0x11d, fcr 1, prim 1.
* Licence: the repository's [LICENSE.md](../LICENSE.md) applies.
