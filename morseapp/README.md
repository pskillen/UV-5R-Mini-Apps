# MORSE 1.17

MORSE opens in QSK. **A paddle or side PTT can transmit** once both contacts have been released and the radio shows CW READY or a split TX frequency. Press **2** for practice or **3** to listen without transmitting. The app uses the selected channel's transmit frequency, calibrated power and firmware checks.

**Battery use.** MORSE keeps the backlight on while the app is open, even in LOCAL and on the waterfall. This uses more battery than letting the screen time out. Press **EXIT** on the CW screen to restore the normal backlight timer.

| Key | Action |
| --- | --- |
| 1 / 2 / 3 | QSK / LOCAL practice / RX ONLY |
| PTT-A / PTT-B | Dit / dah |
| UP / DOWN | Tune in 100 Hz steps or change memory channel |
| 4 / 6 | Decrease / increase speed between 5 and 40 WPM |
| 7 / 8 | Change iambic A/B mode / swap the paddles |
| 0 / 5 | Clear the transcript / toggle the key guide |
| MENU in RX ONLY | Cycle the receive threshold through AUTO, +3, +6 and +10 dB |
| 9 in RX ONLY | Compare the receive EQ presets when supported |
| * | Open the waterfall. Move the marker with 4 or 6. MENU tunes and returns, EXIT returns without tuning |
| EXIT on the CW screen | Leave MORSE and restore normal backlight control |

## Reading the five lines

Sent and received letters use separate rows. The default theme shows sent text in amber, received text in blue and LOCAL practice in white. Sent text comes from completed keying events. It cannot confirm what went over the air.

Receive uses changes in the radio's signal strength across the passband. Other signals and noise can produce letters. Try AUTO first. If noise prints stray letters, use RX ONLY and raise the threshold with MENU. The decoder pauses during a QSK sending run and shares its memory with the waterfall. Opening the waterfall clears the transcript.

In RX ONLY, press 5 to see a timing snapshot. MAX is the longest interval between decoder calls in milliseconds. L counts intervals over 24 ms and R counts those that reset the decoder. Press 0 to clear the text and counters. A gap that hides a whole mark can still lose a letter.

## Decoder test

From this repository's root with [Open-UV5R-Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) in the adjacent folder, run the following host test. It builds a local executable and uses simulated signal levels. It requires no radio.

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror -I../Open-UV5R-Mini/src -Imorseapp \
  morseapp/tests/decoder_host.c morseapp/decoder.c ../Open-UV5R-Mini/src/radio/morse.c \
  -o morse-decoder-test && ./morse-decoder-test
```

A passing run prints `MORSE decoder passed` after checking weak signals, short noise bursts, timing gaps, clock wrap, aborted keying and the two text colours.
