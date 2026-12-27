# Near Rptrs

Find and scan nearby FM repeaters without programming channels. Your Android phone uses its GPS and a cached repeater list. Once connected, you can put the phone away.

<img src="nearby.png" width="192" alt="Near Rptrs List mode with four sample repeaters, bands, score badges and distances in miles">

The screenshot is rendered from the app’s List screen with sample repeater data.

## Pair once

1. On a Bluetooth build of Open UV-5R Mini 1.0.25 or later, install **Nearby repeaters** from [Mini Apps → Listen](https://megathelegend.github.io/Open-UV5R-Mini/remote.html#apps). Open **Apps → NEAR RPTRS** on the radio.
2. Install [RS-NearRepeater for Android](https://mini5r.repeater-scores.app/#phone). Tap **Choose radio**, allow the requested permissions and select your Mini.
3. Enter the radio’s pairing code on the phone. Reopen **NEAR RPTRS** if needed.

## On the radio

- **List** shows distance, band and score. Press **MENU** for details, then **MENU** again to tune. **EXIT** returns to the list.
- **Scan** checks the nearest 40 matches by default. Ten blocks and an `X / Y` counter below the signal meter show the current list position, holding still while paused or receiving. **MENU** stops or resumes. **0** skips temporarily and **1** clears skips.
- **Settings** lets you change the count, minimum score, name length and distance units or refresh the list. Choose distance or score sorting on the phone.

Both PTT buttons use the current repeater when tuned or scanning. PTT is disabled while browsing. Saved channels stay unchanged.

**Offline** uses the last known distances. With Open UV-5R Mini 1.0.26 or compatible expanded-storage firmware, app version 1.4 saves the complete list of up to 100 repeaters across restarts. Names, frequencies, tones, badges, scores, distances and bearings are preserved. Older firmware keeps the five-entry backup. Existing five-entry backups still load after upgrading.

Open List or Scan with the companion connected to refresh the saved list. After downgrading to older firmware, reconnect the phone to replace a full-list backup that the older firmware cannot read.

## Credits

Based on [Open UV-5R Mini](https://github.com/MegaTheLEGEND/Open-UV5R-Mini) and [UV-5R Mini Apps](https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps) by MegaTheLEGEND and contributors. See the [scanner and skip code licence](LICENSE-Open-UV5R-Mini.md) and [apps licence](../LICENSE.md).

Repeater data courtesy of [RepeaterBook](https://www.repeaterbook.com/). Scores and names by [Repeater Scores](https://repeater-scores.app/).

<details>
<summary>Developer notes</summary>

Uses the existing Bluetooth, background and storage APIs. The app borrows 8,848 bytes of scratch space and uses 20 bytes of shared static memory. Storage revision 2 is detected at runtime through its revision and table size, and its capacity is checked before saving. A lossless packed record uses 40 bytes per repeater plus a four-byte header, at most 4,004 bytes. Older firmware still uses the 224-byte, five-entry format.

Complete list transfers save once; unchanged cache replies do not write. Failed saves retry after the existing interval. Writes use only the firmware’s per-app storage API and its existing sectors. No new permanent firmware RAM or channel-name extension is required. Progress refreshes every 80 ms, independently of the slower frequency and signal display updates.

Sanitizer tests cover every list size from 1 to 100, exact 16-character names and badges, restart loading, offline tuning, corrupt records, save failures and scan-progress timing. Maximum-count persistence and save-latency/audio checks on hardware remain separate from these host tests.

From the `nearby` directory on Linux with GCC, run `python3 tests/run.py /path/to/Open-UV5R-Mini` for the sanitizer tests.

</details>
