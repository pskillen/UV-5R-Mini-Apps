# OK FREQS: where the frequencies come from

Collected 2026-12-19. None of the lists below was read from the official document itself: the session that made them could
not reach ctu.gov.cz or aim.rlp.cz. ČRK keeps no official repeater list. Check them against those sources before relying on them, and send corrections.

## Groups

| Group | On the radio | Source | Transmit |
| --- | --- | --- | --- |
| VOLACI A SIMPLEX | 2 m and 70 cm calling and simplex, APRS 144.800, ISS | IARU Region 1 band plan | amateur licence |
| PREVADECE 2M, 70CM | 24 and 38 FM repeaters, shift -600 kHz and -7.6 MHz | see below | amateur licence |
| SDILENE KANALY | 14 voice channels, narrow FM | ČTÚ general authorisation VO-R/16/05.2020-6, in force from 2020-07-01 | 1 W or 5 W e.r.p. as shown, no amplifier, no repeater |
| PMR446 | 16 channels, 446.00625 + 12.5 kHz each | VO-R/3/6.2016-9 | not with this radio: PMR446 needs 0.5 W and a fixed antenna |
| LETECTVI | emergency, FIS, VOLMET, LKPR, LKTB, LKMT, LKKV, LKPD | ŘLP VFR Manual ENR 7 (edition 03 SEP 26) and eAIP | receive only |

The firmware's own transmit limits still apply after tuning: by default it transmits only in the amateur bands.

## Repeaters

From the mapy73.pl database ([github.com/Hotel-Foxtrot-Tango-Echo/przemienniki-mapy73pl](https://github.com/Hotel-Foxtrot-Tango-Echo/przemienniki-mapy73pl),
`db/cz`, updated 2026-12-15), checked against the przemienniki.net export
([github.com/przemienniki/baza-przemiennikow](https://github.com/przemienniki/baza-przemiennikow)). Only repeaters marked
working with FM are listed. DMR-only, switched off, and FM entries that are probably digital are left out.

The tone is the CTCSS tone sent on transmit. No tone means carrier access or none known. The receive tone is left off, so
everything on the output is heard, except where the repeater is known to send the tone too (OK0AE): there it is also
the receive tone.

Uncertain entries:

| Repeater | Why |
| --- | --- |
| OK0AE | corrected 2026-12-21 by the app's author: CTCSS 77.0 on receive and transmit (both databases had carrier access) |
| OK0AC, OK0ACC | the same frequency and site, different tones (88.5, 136.5); one probably replaced the other |
| OK0I, OK0T (2 m) | the same frequency in Teplice; OK0I may be an old entry |
| OK0AD | mapy73 says a 1750 Hz burst, przemienniki.net says 88.5; listed with no tone |
| OK0PI (2 m) | 88.5 in mapy73, 100.0 in przemienniki.net; 88.5 is listed |
| OK0AH, OK0EB | carrier or unknown access; another source says 88.5 |
| OK0H | listed as working, an older page says the site was taken down |
| OK0BEZ | DMR OK0ZAT is on the same frequency since 2025 |
| OK0DIT | FM and DMR on one frequency |

The 1750 Hz burst is not sent by the app. OK0C and OK0O also take CTCSS 136.5, which is set.

## Air

The channels named in the 8.33 kHz raster are tuned to their real frequency: channel 122.160 is 122.15833 MHz. The row shows
the channel name. Left out because the sources disagree: the glider and balloon air-to-air channels, ACC sectors other than
SL and NL, and the Ruzyne Radar frequencies.

## Shared channels

The names are the app's own: VHF1 to VHF5 and UHF1 to UHF9, numbered up from the lowest frequency in each band. VO-R/16 does not number them.

VO-R/16/05.2020-6 also lists data-only channels (149.125, 149.250, 155.725, 156.150, 448.070, 448.170 MHz); they are not in
the list. On the 1 W channels set the radio to LOW power. Its LOW output has not been measured.

## Reporting a mistake

A wrong frequency, tone or name can be reported as an issue at
https://github.com/michalsiman/UV-5R-Mini-Apps/issues. Group 7 in the app (O APLIKACI) shows the same address.
