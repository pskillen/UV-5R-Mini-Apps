# BACKUP

**Experimental. Not yet checked on a radio.** BACKUP sends two complete reads of the radio's internal and external flash to a compatible local receiver over the programming cable. It has no restore command. Use it only for a radio you own.

The copy includes firmware, calibration, settings, channels, app data and any secrets stored there. Treat both the cable and receiver as trusted. Keep the files private, off shared drives and out of bug reports. The transfer itself has no encryption or authentication.

**Installing BACKUP changes the radio.** Open stores an app on the external chip and can copy it into an internal cache when it opens. Open checks for settings changes on normal key presses, including opening and closing an app. It can save pending changes or migrate older records. BACKUP does not change settings or disable these checks. The result reflects the radio after installation and startup. Keep an independent backup and rescue method. BACKUP needs a working radio that can run Open.

## What the screens mean

![BACKUP waiting for the receiver with PTT released](backup.png)

1. Close any background apps on the radio and disconnect other programming and remote-control software. Open **MENU → APPS → BACKUP**. Keep both PTT buttons released. **START RECEIVER** means the app has claimed both PTT contacts and the cable. A local receiver implementing [wire version 1](WIRE.md) is required separately.
2. Start the receiver within one minute. Compare **CHECK** with the last four hexadecimal digits of its session code. If they differ, cancel the transfer. The code helps spot a mix-up. It cannot prove who is on the other end.
3. Only while BACKUP shows **HOLD PTT-B 1 SEC**, and only if the codes match and you intend to send both chips, hold PTT-B until **RELEASE PTT-B**, then release it. Open normally uses PTT to transmit outside this app. **Do not press PTT on a different screen, if the radio is locked, or if the prompt is missing.** If the prompt expires, start again.
4. **PASS 1 OF 2** and **PASS 2 OF 2** show the chip and overall percentage sent. Allow at least 23 minutes for both passes. The transfer can continue while the screen is asleep.
5. **TRANSFER ENDED** means the radio has finished sending. Check the receiver's result before trusting any files. It must have received 1 MiB internal and 2 MiB external twice, matched both passes byte for byte and checked the final reply. The receiver then waits for 50 ms of silence and checks for pending input before closing the port. It rejects any extra bytes it detects through that check. Later bytes can go undetected.

**STOPPED**, an unexpected screen, a timeout or a mismatch invalidates the attempt. Keep PTT released, close the app and discard partial files. Each fresh attempt requires approval again.

**To cancel, stop the receiver immediately.** Keep both PTT buttons released. Press and release **EXIT**. The first press may only wake the screen or close help. If BACKUP is still open, press **EXIT** again. Check for **STOPPED** or a return to the menu.

Open's input feature claims both PTT contacts while the app is open, including on its error and completion screens once claimed. The supported source samples these separately from remote keypad events. It mutes contacts held across app closure until released. A swapped PTT mapping, a cable fault or a different system build can affect what the radio sees. No physical testing has established how a particular radio behaves.

**Keep the cable exclusive.** In the reference system a CHIRP session can take the link and return to the main screen without the usual app cleanup. Stop the receiver and keep PTT released if that happens. Do not rely on PTT working normally until the system has reset its input claims.

## Build and check

The app uses the usual [source and manifest layout](../README.md). It requires both serial and input features. The reference is [Open-UV5R-Mini at 0992af5](https://github.com/MegaTheLEGEND/Open-UV5R-Mini/tree/0992af58aaf8ff6ba751e98c084e5bd84af74484), using its shared NRF and NRFB app ABI. The same module runs on either target. A build for a given system does not identify the attached radio.

With that Open checkout beside this repository, run the host check from this repository. It uses GCC, the zlib development headers, Open's real serial and input handlers and synthetic chip data only.

```sh
open=../Open-UV5R-Mini
out=$(mktemp -d)
gcc -std=c11 -O2 -Wall -Wextra -Werror -I"$open/src" \
  backup/tests/host.c backup/backup.c "$open/src/app/input.c" "$open/src/app/serial.c" \
  -lz -o "$out/backup-host"
"$out/backup-host"
```

To check the actual app link offline with a prepared Open site toolchain in `build/site/toolchain`, run the following from this repository. It builds in memory without installing anything.

```sh
export UV5R_APPS="$PWD"
cd ../Open-UV5R-Mini
node --input-type=module -e '
  import {buildExtra} from "./tests/userbuild.mjs";
  const app = await buildExtra("backup");
  console.log(app.name, app.size, app.flags);
'
```
