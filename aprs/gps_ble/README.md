# APRS BLE GPS updates

The APRS app accepts position updates from a phone over the firmware's BLE serial link (Nordic UART Service) while it
is open or running as `MODULATION = APRS`. The phone connects only for a short burst, writes one line, and disconnects.
The position is kept in RAM for the next beacon (and for distance calculations); the static `LAT`/`LON` in the app
settings stays the flash default and is not overwritten.

## Radio side

1. Pair the phone once (the default firmware, `ENABLE_BT_PAIRED_ONLY=1`, only lets paired hosts use the serial link):
   - On the radio: MENU → BLUETOOTH → **BT SERIAL**, press **5** (pairing mode). The radio shows `PAIRING ON` and the
     six-digit code when the phone asks.
   - On the phone: Settings → Bluetooth → pair with the radio (name: MENU → SYSTEM → RADIO NAME); enter the code shown
     on the radio. Leave BT SERIAL with EXIT.
   - Keep **BLUETOOTH ON** off after pairing: the APRS app starts the serial link itself while it is open / in APRS
     mode. With BLUETOOTH ON the radio uses a private changing address and the core monitor also uses the link; the
     APRS app still takes the receive handler while active, but the own-address mode is simpler for fixed-address
     clients.
2. Open **APRS** (or set a side's `MODULATION` to `APRS`). The app advertises the serial service:

   | | UUID |
   |---|---|
   | Service (Nordic UART) | `6e400001-b5a3-f393-e0a9-e50e24dcca9e` |
   | RX (phone writes to the radio) | `6e400002-b5a3-f393-e0a9-e50e24dcca9e` |
   | TX (radio notifies, not needed here) | `6e400003-b5a3-f393-e0a9-e50e24dcca9e` |

3. When a fix is accepted the app list bottom line shows the call sign followed by `GPS <age>` (for example
   `LU9XYZ-1 GPS 3M`). Until then the static `LAT`/`LON` from the settings is used.

## Payload

One line per update; ATT writes are split into 20-byte chunks by the client, the radio joins them.

```text
$GPS,<latitude>,<longitude>\n
```

`latitude` and `longitude` are signed decimal degrees (for example `$GPS,-34.603722,-58.381592`). The radio converts
them to APRS `DDMM.mmN/DDDMM.mmW` in 1/100 minute (about 18 m) for the beacon and checks the ranges.

Also accepted (minimal NMEA 0183 support, no `malloc`, checksum after `*` ignored):

- `$GPRMC,hhmmss.ss,A,ddmm.mmmm,N/S,dddmm.mmmm,E/W,...` — needs status `A` and valid `N/S`/`E/W`;
- `$GPGGA,hhmmss.ss,ddmm.mmmm,N/S,dddmm.mmmm,E/W,<quality>,...` — needs fix quality `1`–`8` and valid `N/S`/`E/W`.

A `$GPS` line without the trailing newline is also committed once the input has been idle for 200 ms; a newline is
still recommended. Invalid lines and lines without a fix are ignored and leave the previous position in place.

## Option 1: Web Bluetooth page (PWA) + MacroDroid

`index.html` in this folder is self-contained (no external resources). Serve it from any **HTTPS** origin (Web
Bluetooth requires a secure context; `localhost` works for testing) and open it in **Chrome or Edge on Android**
(Web Bluetooth is not available in iOS Safari).

1. On the phone with the radio paired and the APRS app/mode active, open the page once and tap **Connect & send** (or
   **Use GPS & send**). Allow location and Bluetooth; select the radio in the browser chooser. This stores the
   device permission for the next step. The page writes `$GPS,lat,lon\n` and disconnects.
2. MacroDroid macro, trigger **Interval** (for example every 5 or 10 minutes):
   - **Force Location Update** — block next actions until complete, timeout 10 s, output dictionary variable `loc`
     (keys `lat`, `lon`, `uncertainty`, `link`).
   - **Open Website** — `https://YOUR-HOST/gps_ble/index.html?lat={v=loc[lat]}&lon={v=loc[lon]}&auto=1`.
     With `auto=1` the page looks for the previously permitted device (`navigator.bluetooth.getDevices()`) and sends
     without showing the chooser; if the browser refuses that, it logs an error and the page's button does it by hand.
3. The page also has `Use GPS & send` for a manual test: it calls `navigator.geolocation.getCurrentPosition()` with
   high accuracy and sends the result.

Caveat: Chrome may require the tab in the foreground or a user gesture for the first connection; the automatic
MacroDroid path is not hardware-tested on a phone. If the browser cannot pair or auto-connect, pair the radio first as
above and use Option 2.

## Option 2: MacroDroid + an intent-capable BLE terminal

The Play Store **Serial Bluetooth Terminal** has no external "send" intent. Use the free open-source
[SteinOv/SimpleBluetoothLeTerminal](https://github.com/SteinOv/SimpleBluetoothLeTerminal) (`tasker-integration`
branch; APK in its releases), which speaks the Nordic UART Service above and accepts `command=connect/send/disconnect`
intents:

- Component for all three: package `de.kai_morich.simple_bluetooth_le_terminal`, class
  `de.kai_morich.simple_bluetooth_le_terminal.SerialService`.
- Connect: `command=connect`, `macAddress=<radio's BLE address>`, `reconnectTimeout=2000` (ms).
- Send: `command=send`, `text=$GPS,{lat},{lon}\n` (include the newline; a `$GPS` line is also committed after 200 ms
  idle).
- Disconnect: `command=disconnect`.

Find the radio's address with a BLE scanner (nRF Connect) while the APRS app is advertising; it is the radio's stable
own address (same after restarts).

MacroDroid macro (trigger **Interval**, e.g. every 5 or 10 minutes):

1. **Force Location Update** — block, timeout 10 s, output dictionary `loc`.
2. **Send Intent** — target **Service**, package/class above, extras `command=connect`, `macAddress=<address>`.
3. **Wait Before Next Action** — about 2 s (connection interval plus service discovery).
4. **Send Intent** — target **Service**, same package/class, extras `command=send`,
   `text=$GPS,{v=loc[lat]},{v=loc[lon]}\n` (MacroDroid magic text; newline optional for `$GPS`).
5. **Wait Before Next Action** — about 0.5 s.
6. **Send Intent** — target **Service**, same package/class, extra `command=disconnect`.

Notes: Android may restrict starting a background service from another app on recent versions; if the service intent
is refused, open the terminal once or use the Tasker/Locale BLE plugin (`nl.steinov.bletaskerplugin`) from MacroDroid's
**Tasker/Locale Plugin** action. This path was not hardware-tested on Android either; the radio side was tested with a
Linux BLE client (bleak) writing the same payload to the Nordic UART RX characteristic.
