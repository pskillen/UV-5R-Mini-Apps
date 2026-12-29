# Apps for the UV-5R Mini

The apps of [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) that are not part of the firmware. Each one is a
single C file or, for the bigger ones, a few C or C++ files. Install them from the [Apps page](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps): they go into
the radio's external flash and leave the main flash alone.

On the radio they are under **MENU → APPS** (the Bluetooth ones under **MENU → BLUETOOTH**), with a number beside each one:
type that number to jump to it. The numbers are the menu's, so they shift as apps are installed or deleted.

**Digital voice on the speaker needs the wire mod**, a wire soldered inside the radio. Without it the digital apps show the call
details (who, which group) and the speaker stays silent, because the radio's sound output is busy listening. With Listen on
(the Remote page) the decoded voice goes to the phone; not yet tried with a real call. SSTV pictures, FLEX pages and
analog sound for Listen work either way. Each app looks for the wire when it opens, says what it found, and uses the wire if it
is there. **MENU > SYSTEM > RX AUDIO** (AUTO) can set the input by hand. Systems before RX AUDIO only support the wire, except in SSTV.

| App | What | Category |
| --- | --- | --- |
| [AES TEXT](aestext) | **Research only, for a dummy load.** Encrypted text in servers and channels | Digital |
| [ANTENNA](antenna) | antenna lengths for a frequency | Tools |
| [APRS KISS](aprs_kiss) | bidirectional APRS KISS TNC over Bluetooth LE (aprs.fi, APRSdroid, Garmin Connect IQ) with 2 KB store-and-forward cache, TEL telemetry, background MODULATION mode, station list, messages and frequency presets | Bluetooth |
| [BITCHAT](bitchat) | the [Bitchat](https://github.com/permissionlesstech/bitchat) mesh over Bluetooth: public and private chats | Bluetooth |
| [BREAKOUT](breakout) | a game | Games |
| [CALC](calc) | a calculator | Tools |
| [CW BEACON](cwbeacon) | a line of Morse, once or every few minutes; keeps your text | Digital |
| [D-STAR](dstar) | **Tested on a real radio (NRFB V0.05).** D-STAR calls with voice, names and messages; receive only; **no voice on the speaker without the wire mod** | Listen |
| [DMR](dmr) | **Tested on real radios (NRF and NRFB V0.05); weak calls can be hard to understand.** Both time slots: color code, talkgroup, who talks, and the voice; text messages and trunked systems; receive only; **no voice on the speaker without the wire mod** | Listen |
| [DODGE](dodge) | a game | Games |
| [DPMR](dpmr) | dPMR calls with voice; receive only; **no voice on the speaker without the wire mod** | Listen |
| [GLASS](glass) | hundreds of MHz on one screen; receive only | Listen |
| [LEVEL](level) | signal levels, to compare antennas | Tools |
| [LOCKEE](lockee) | a radio locked to a few channels (children, a company, an event): channels and PTT only, a PIN for the owner; a home screen | Tools |
| [M17](m17) | M17 calls with voice (Codec 2); receive only; **no voice on the speaker without the wire mod** | Listen |
| [MATRIX DSP](matrix) | falling green characters with adjustable speed | Tools |
| [MDC ID](mdcid) | MDC1200 unit numbers; receive only | Digital |
| [MESHCORE](mesh-apps/meshcore) | **Experimental.** Send and receive channel and direct texts through a MeshCore companion over direct BLE with central pairing firmware, or through the PC bridge. | Bluetooth |
| [MESHTASTIC](mesh-apps/meshtastic) | **Experimental.** Send and receive DMs and channel 0 broadcasts through a Meshtastic node. Fixed or random PINs need central pairing firmware. NO_PIN remains available. View peers and last-heard times. | Bluetooth |
| [METRONOME](metronome) | 30 to 240 beats a minute | Tools |
| [MINES](mines) | a game | Games |
| [MORSE KOCH](koch) | learn Morse by ear in guided lessons (Koch method) | Tools |
| [NEAR RPTRS](nearby) | Find and scan nearby FM repeaters with Bluetooth and the [Android companion](https://mini5r.repeater-scores.app/#phone). | Listen |
| [NIGHT VISION](nightvision) | black background and crisp green text, with 100% active and 15% standby screen backlight; not optical night vision | Tools |
| [NZ RPTRS](nzrptrs) | New Zealand repeaters, Auckland first: UP/DOWN step through them, each step tunes live with shift and tone | Tools |
| [OK FREQS](okfreq) | Czech frequencies: calling, OK0 repeaters with shift and tone, shared channels, PMR446, air | Tools |
| [PAGER](pager-decoder) | **Experimental.** POCSAG 512/1200/2400 and FLEX 1600/3200/6400 at the same time, no wire needed. As modes too. Its [web page](pager-decoder/web) lists the messages with their times | Listen |
| [REFLEX](reflex) | how fast are you | Games |
| [RAILROAD](railroad) | the analog railroad channels of the AAR (US and Canada), scanned with the radio's squelch; receive only | Listen |
| [RNS TNC](rns_tnc) | **Experimental; TX and cable/BLE links bench-tested; 1200/2200 RX with own 2x-sampling decoder and FX.25.** A KISS TNC for Reticulum: frequency, RX/TX counters and Reticulum logo on screen; MTU 224, no AX.25 header | Digital |
| [SAT](sat) | FM satellites with the Doppler shift followed; receive only | Listen |
| [SDR](sdr) | a panadapter: the band as a spectrum over a waterfall; listening in FM, NFM, AM or USB with the station's tone read; the strongest signals listed, your channels marked, bands, skips, and one frequency's level big; receive only | Listen |
| [SOFT TNC](softtnc) | a KISS TNC for APRS and packet radio (1200 Bd), over Bluetooth or the cable, that decodes the received sound in software; a [web page](https://uv5r-tnc.ok1cdj.com/) with a packet terminal; **no hardware modification needed** | Digital |
| [SSTV](sstv) | pictures in Robot 36 and PD120, as sent by the ISS, on the display and over Bluetooth to a [web page](https://uv5r-sstv.ok1cdj.com/); tuning for the Doppler shift; receive only; **no hardware modification needed** | Digital |
| [TONECALL](tonecall) | tone bursts for repeaters | Tools |
| [DECK](deck) | the radio run from a full screen page: frequency, signal graph, tuning, squelch, channels; the page cannot transmit | Tools |
| [WEB DEMO](webdemo) | an example for app writers: an app with a [web page of its own](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/main/docs/WEB-APPS.md) in `web/` | Tools |
| [YSF](ysf) | **Tested on a real radio (NRFB V0.05).** Yaesu System Fusion calls with voice (DN and VW); receive only; **no voice on the speaker without the wire mod** | Listen |
| [ZONES](zones) | lists the zones (written by the CPS or Codeplug Studio) and a zone's channels, and puts the selected side in a zone; needs a system with the zone feature table | Tools |
| [2.4G FINDER](finder) | experimental: how strong one 2.4 GHz signal is, to walk toward it (a Wi-Fi router, a wireless camera); receive only, not while a phone is connected | Tools |
| [2.4G SCOPE](scope24) | experimental: what is on the air from 2400 to 2483 MHz (Wi-Fi, Bluetooth), seen with the radio's own Bluetooth receiver; receive only, not while a phone is connected | Tools |
| [AUDIO LINK](audiolink) | what the radio hears, to a phone over Bluetooth; press Listen on the Remote tab | Bluetooth |
| [BT SPEAKER](btspeaker) | the radio as a Bluetooth speaker for a phone or PC, or its sound as an FM broadcast; needs a system with classic Bluetooth | Bluetooth |
| [BEEP REPLY](beep_reply) | answers with a call sign in Morse after receiving a signal | Tools |
| [REVERSI](reversi) | flip the other side's discs on an 8x8 board, against the radio or a second player | Games |
| [DROP FOUR](dropfour) | four in a row, against the radio or a second player | Games |
| [FLASH MAP](flashmap) | a read-only map of the external flash, with a hex or text dump | Tools |
| [MINI SIEGE](minisiege) | a small medieval strategy game | Games |
| [MPT 1327](mpt1327) | **Test.** An MPT 1327 control channel through the radio chip's modem; receive only | Listen |
| [NXDN](nxdn) | NXDN48 and NXDN96 calls with voice; receive only; **no voice on the speaker without the wire mod** | Listen |
| [P25](p25) | **Tested on real radios.** P25 Phase 1 calls with voice; receive only; **no voice on the speaker without the wire mod** | Listen |
| [P25-P2](p25p2) | experimental: P25 Phase 2 calls with voice, followed from a site's control channel; receive only; **no voice on the speaker without the wire mod** | Listen |
| [DMR-E](dmre) | experimental: DMR calls, encrypted ones too **with a key you put in** (your own radios, or a system whose owner gave you the key); no key is guessed; receive only; **no voice on the speaker without the wire mod** | Listen |
| [DPMR-E](dpmre) | experimental: dPMR calls, encrypted ones too **with a key you put in** (your own radios, or a system whose owner gave you the key); no key is guessed; receive only; **no voice on the speaker without the wire mod** | Listen |
| [M17-E](m17e) | experimental: M17 calls, encrypted ones too **with a key you put in** (your own radios, or a system whose owner gave you the key); no key is guessed; receive only; **no voice on the speaker without the wire mod** | Listen |
| [NXDN-E](nxdne) | experimental: NXDN calls, encrypted ones too **with a key you put in** (your own radios, or a system whose owner gave you the key); no key is guessed; receive only; **no voice on the speaker without the wire mod** | Listen |
| [P25-E](p25e) | experimental: P25 Phase 1 calls, encrypted ones too **with a key you put in** (your own radios, or a system whose owner gave you the key); no key is guessed; receive only; **no voice on the speaker without the wire mod** | Listen |
| [P25-P2-E](p25p2e) | experimental: P25 Phase 2 calls, encrypted ones too **with a key you put in** (your own radios, or a system whose owner gave you the key); no key is guessed; receive only; **no voice on the speaker without the wire mod** | Listen |
| [RADIO ID](radioid) | the radio's factory record, read only | Tools |
| [RICKROLL](rickroll) | a chorus as tones on the selected channel; it transmits | Tools |
| [SEA BATTLE](seabattle) | naval battle against the radio | Games |
| [SIMPLE HOME SCREEN](simplehome) | the channel name in large letters with a short menu; a home screen | Tools |
| [ENHANCED SPECTRUM](spectrum2) | the UV-K5 spectrum | Tools |
| [THEME](theme) | the colors and fonts of the radio's screens | Tools |
| [TNC BLE](tnc_ble) | a KISS TNC over Bluetooth for phone APRS apps, or over the cable | Bluetooth |
| [APRS](aprs) | positions, stations heard and messages; 16-entry inbox for individual messages, received alerts/emergencies, general bulletins/announcements and configured `LISTEN GROUP 1/2` standard group bulletins with notifications; reply-ACK, retries, BLE GPS position updates (paired phone, `$GPS` or NMEA, SAVE POS), ISO 3166-1 country frequency templates; background `MODULATION = APRS` receive and test notes in [aprs/README.md](aprs/README.md) | Digital |
| [BLE SCAN](btscan), [BLE SPAM](blespam), [BT BEACON](btbeacon), [BT CHIRP](btchirp), [BT INFO](btinfo), [BT SERIAL](btserial), [FIND HUB](findhub) | Bluetooth tools | Bluetooth |
| [CHANNELS](chbook), [FREQ COPY](fcopy), [FREQ LIST](freqlist), [HAM REF](hamref), [MORSE](morseapp), [SIGNAL METER](meter), [SPECTRUM](spectrum), [TIMER](timer), [WATERFALL](waterfall) | were part of the system until 1.0.17 | Tools |
| [MARINE](marine), [SNAKE](snake), [SUB-GHZ](subghz), [TEXT](text) | were part of the system until 1.0.17 | Listen, Games, Digital |
| [TRUNK](trunk) | an experiment: the calls of a P25 trunked system, read from its control channel; no voice, receive only | Listen |

Most of these have only been tried on a PC and in an emulator. What was tried on a radio is in the firmware's
[testing.md](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/main/testing.md).

## An app's folder

| File | What |
| --- | --- |
| `manifest.json` | what the page needs to know about it |
| `NAME.c` | the app: one C file with a `USER_APP` line. Or several files, `.c`, `.cpp`, `.h` and `.hpp`, listed in the manifest |
| `NAME.png` | the picture on its card, square |

```json
{
  "name": "CALC",
  "title": "Calc",
  "version": "1.0",
  "author": "@octocat",
  "category": "Tools",
  "description": "A calculator with eight digits.",
  "source": "calc.c",
  "picture": "calc.png"
}
```

| In the manifest | What it is |
| --- | --- |
| `name` | the name on the radio, the same as in `USER_APP` |
| `title` | the name on the card |
| `version` | raise it with every change: the page offers an update when it is higher than the radio's |
| `author` | who made the app: one GitHub username with an `@`, as in a CODEOWNERS file, `"@octocat"`. The card links it to that profile (optional) |
| `category` | Tools, Listen, Digital, Games, Bluetooth or Other |
| `description` | the text on the card; supports `[label](https://example.com/)` links on updated installers |
| `source`, `picture` | the files. The folder, the source and the picture have the same name |
| `sources` | instead of `source` for several files: a list, the one with `USER_APP` first (`"sources": ["big.cpp", "part.cpp", "part.hpp"]`) |
| `news` | what this version brought, in a few words (optional) |
| `needs` | a system function that an older system may not have (optional) |
| `system` | the oldest system it installs on, "1.0.18" for example (optional). The site builds it only for that system and newer |
| `classic` | `true`: it needs classic Bluetooth. The page then installs it only on a radio whose system has it (optional) |
| `fmtx` | `true`: it can send out on the FM broadcast band. The card says so when the radio's system has that switched off (optional) |
| `warning` | a warning on the card, with the same link format (optional) |
| `quiet` | `true`: its keys leave dual watch alone, for games (optional) |
| `id` | only for the apps that were part of the firmware once |

The site has a copy of this repository, made again once a day, and looks here when you open it: a change shows up on the Apps
page within minutes.

How to write one: [MAKE-APPS.md](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/main/docs/MAKE-APPS.md). Pull requests are
welcome. Your own apps can also stay in your own repository: paste its link on the Apps page.

## Checking a change

The tests are in the firmware's repository, which expects this one next to it (or its folder in `UV5R_APPS`):
`python tests/extra_host.py`, `node tests/userapp_host.mjs`, `node tests/bitchat_host.mjs`.

## Reports about an app

The Apps page shows each app's open issues and how many people said it works. Both come from the issues here: the forms
"App problem" and "It works on my radio". `.github/workflows/app-issues.yml` gives an issue the label `app: NAME`, closes
the "works" reports, and writes the counts to `issues.json` on the branch `stats`, with the downloads of the release
`installs`, which the firmware's page uses as its install count.

## Licence

[MIT with the Commons Clause](LICENSE.md). If you share it or something made from it, credit this project and link to
the original repository. You may use, copy, change and share these apps, also inside a business. You may
not sell them. This summary is not the licence; the text in [LICENSE.md](LICENSE.md) is.

Third-party code keeps its own licence, for example mbelib (ISC, the `MBELIB-COPYRIGHT` file beside it),
`m17/codec2.c` (from Codec 2 by David Rowe, changed; LGPL 2.1, the `CODEC2-LICENSE` file beside it) and `flashmap/flashmap.c` (Armel F4HWN, Apache-2.0, as its header says).
