# Apps for the UV-5R Mini

The apps of [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) that are not part of the firmware. Each one is a
single C file or, for the bigger ones, a few C or C++ files. Install them from the [Apps page](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps): they go into
the radio's external flash and leave the main flash alone.

On the radio they are under **MENU → APPS** (the Bluetooth ones under **MENU → BLUETOOTH**), with a number beside each one:
type that number to jump to it. The numbers are the menu's, so they shift as apps are installed or deleted.

| App | What | Category |
| --- | --- | --- |
| [AES TEXT](aestext) | **Research only, for a dummy load.** Encrypted text in servers and channels | Digital |
| [ANTENNA](antenna) | antenna lengths for a frequency | Tools |
| [BACKUP](backup) | **Experimental.** Two complete flash reads with on-radio approval and a separate wired receiver | Tools |
| [BITCHAT](bitchat) | the [Bitchat](https://github.com/permissionlesstech/bitchat) mesh over Bluetooth: public and private chats | Bluetooth |
| [BREAKOUT](breakout) | a game | Games |
| [CALC](calc) | a calculator | Tools |
| [CW BEACON](cwbeacon) | a line of Morse, once or every few minutes | Digital |
| [DMR](dmr) | **Experimental, not yet tried on a radio.** Both time slots: colour code, talkgroup, who talks, and the voice; text messages and trunked systems; receive only; needs the receive-audio wire | Listen |
| [DODGE](dodge) | a game | Games |
| [GLASS](glass) | hundreds of MHz on one screen; receive only | Listen |
| [LEVEL](level) | signal levels, to compare antennas | Tools |
| [MDC ID](mdcid) | MDC1200 unit numbers; receive only | Digital |
| [METRONOME](metronome) | 30 to 240 beats a minute | Tools |
| [MINES](mines) | a game | Games |
| [PAGER](pager-decoder) | **Experimental: run on a radio, no real page heard yet.** POCSAG 512/1200/2400 and FLEX 1600/3200/6400 pages; POCSAG can use the chip's own modem without the wire, FLEX needs the receive-audio wire | Listen |
| [REFLEX](reflex) | how fast are you | Games |
| [SAT](sat) | FM satellites with the Doppler shift followed; receive only | Listen |
| [TONECALL](tonecall) | tone bursts for repeaters | Tools |
| [ZONES](zones) | puts the selected side in a zone written by Codeplug Studio, and lists a zone's channels; UP, DOWN and the channel scan then stay inside it; needs a system with the zone feature table | Tools |
| [APRS](aprs) | positions, stations heard and messages | Digital |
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
| `category` | Tools, Listen, Digital, Games, Bluetooth or Other |
| `description` | the text on the card |
| `source`, `picture` | the files. The folder, the source and the picture have the same name |
| `sources` | instead of `source` for several files: a list, the one with `USER_APP` first (`"sources": ["big.cpp", "part.cpp", "part.hpp"]`) |
| `news` | what this version brought, in a few words (optional) |
| `needs` | a system function that an older system may not have (optional) |
| `system` | the oldest system it installs on, "1.0.18" for example (optional). The site builds it only for that system and newer |
| `warning` | a warning on the card (optional) |
| `quiet` | `true`: its keys leave dual watch alone, for games (optional) |
| `id` | only for the apps that were part of the firmware once |

The site has a copy of this repository, made again once a day, and looks here when you open it: a change shows up on the Apps
page within minutes.

How to write one: [MAKE-APPS.md](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/blob/main/docs/MAKE-APPS.md). Pull requests are
welcome. Your own apps can also stay in your own repository: paste its link on the Apps page.

## Checking a change

The tests are in the firmware's repository, which expects this one next to it (or its folder in `UV5R_APPS`):
`python tests/extra_host.py`, `node tests/userapp_host.mjs`, `node tests/bitchat_host.mjs`.

## Licence

[MIT with the Commons Clause](LICENSE.md). If you share it or something made from it, credit this project and link to
the original repository. You may use, copy, change and share these apps, also inside a business. You may
not sell them. This summary is not the licence; the text in [LICENSE.md](LICENSE.md) is.

Third-party code keeps its own licence, for example mbelib (ISC, the `MBELIB-COPYRIGHT` file beside it) and
`flashmap/flashmap.c` (Armel F4HWN, Apache-2.0, as its header says).
