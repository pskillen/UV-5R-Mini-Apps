/* Open-UV5R-Mini: APRS (ENABLE_APP_APRS, Sean asked 2026-11-27): MENU -> APPS -> APRS.
 *
 * While open, the selected side listens on the APRS frequency (`REGION` setting, or the radio's REGION item when
 * AUTO: 144.390 MHz US, 144.800 EU/UK, 145.175 AU; presets for NZ, AR/UY, BR, JP, CN, KR and TH; or a typed FREQ);
 * the VFO is put back when it closes, and nothing is saved meanwhile (APP_HoldSaves).
 *
 *   Receive   through the BK4819's FSK modem (radio/fskrx.c, experimental, not tried on a radio yet). Heard
 *             stations are listed newest first: call, kind, distance (when both positions are known). The line under
 *             the title shows how far the receiver gets: sync words found, good frames, bad checksums.
 *   Send      1 sends our position report now (radio/aprs.c, Bell 202 1200/2200 from the BK4819's tone generator,
 *             keyed by the app with RADIO_TxTone(17, false) + REG_71/72 to avoid the NRFB 1.0.26 TxMonitor REG_48
 *             bug), through the normal transmit checks (TX lock: only where the radio may transmit). With BEACON set,
 *             it is also sent every 10, 20 or 30 minutes while the app is open.
 *   Settings  * : MENU picks a row, UP/DOWN change it (call sign, position and frequency are typed), MENU keeps it,
 *             EXIT puts it back. FREQ is typed in MHz (none: AUTO, the radio's region); REGION chooses AUTO or a
 *             standard 2 m APRS frequency (US/CA, EU/UK, AU, NZ, AR/UY, BR, JP, CN, KR, TH), and CUSTOM when FREQ was
 *             typed to something else. The frequency is kept in the app's own flash.
 *             The rows: FREQ, REGION, call sign (keypad letters, ui/textentry.h: 2 = A B C 2 ..., F numbers), SSID,
 *             icon, latitude and longitude (typed DDMM.m, * flips N/S or E/W), the beacon time and the receive mode
 *             (1200/2200 Bell 202 or 1200/2400 FFSK). Kept with the radio's settings.
 *
 *   Messages  2 : who to, the text, SEND, and the last messages to us. One to us opens by itself (unless something is being
 *             typed or set), MENU answers it. Numbered messages to us are acknowledged; ours carry a number, and the
 *             screen says when the other station has it. Kept while the radio is on.
 *
 *   Mode      MODULATION can be APRS (as the data band of bigger radios): the main screen's side then decodes APRS on its
 *             own frequency in the background, its sound off. A station heard shows on the main screen's bottom for 8 s
 *             (call, distance and direction, or what it sent), a message to us with the envelope, and is acknowledged.
 *             The timed beacon goes out from there too. The list and the messages are here when the app is opened.
 *
 * Timed beacons and acknowledgements wait until nobody else is on the channel (RADIO_Carrier).
 *
 *   GPS       while the app is open or running as the MODULATION=APRS mode it also advertises the firmware's BLE serial
 *             link (Nordic UART Service). A paired phone connects, writes "$GPS,<lat>,<lon>\n" (signed decimal
 *             degrees) or an NMEA $GPRMC/$GPGGA line with a fix, and disconnects. The fix is kept in RAM (1/100
 *             minute) and used for beacons and distances; LAT/LON in the settings stay the static flash default.
 *
 * Keys on the list: UP/DOWN pick, MENU the station's details, 1 beacon, 2 messages, 0 the other receive mode, * settings,
 * EXIT back. */
#include "app/userapp.h"
#define APP_MODE 1                       /* MODULATION: APRS (gAppMode) */
#include "app/app.h"
#include "app/appdata.h"
#include "app/keys.h"
#include "app/monitor.h"
#include "bt/bt.h"
#include "driver/bk4819.h"
#include "driver/st7735s.h"
#include "radio/aprs.h"
#include "radio/ax25.h"
#include "radio/fskrx.h"
#include "radio/radio.h"
#include "radio/txlock.h"
#include "ui/helper.h"
#include "ui/status.h"
#include "ui/textentry.h"
#include "ui/theme.h"

#define HEARD_N      6u                  /* 8 until 1.3: apps have 1536 bytes of RAM */
#define ROW_Y(r)     ((uint8_t)(26u + 11u * (r)))
#define SAY_MS       2500u
#define DUP_MS       30000u              /* the same packet again (digipeated) within this: counted, not listed */
#define PRE_FLAGS    36u                 /* 240 ms of flags before the frame */

typedef struct {
	AprsHeard_t h;
	uint32_t    t;                       /* gAppsUptimeMs when last heard */
	uint8_t     count;
} Heard_t;

enum { V_LIST, V_DETAIL, V_MSG, V_READ, V_TYPE, V_SET, V_EDIT };   /* V_TYPE: a field of V_MSG */
enum { S_FREQ, S_REGION, S_CALL, S_SSID, S_ICON, S_LAT, S_LON, S_BEACON, S_MODE, S_N };
#define FREQ_KEY   0x46525031u          /* the tag of the kept frequency */

/* Standard 2 m APRS frequencies. AUTO follows the radio's REGION item (US 144.390,
 * AU 145.175, else 144.800). US: North America; EU: Europe/UK/Africa/Middle East;
 * AR: Argentina/Uruguay/Paraguay; JP: 1200 baud. Kept as the frequency in FREQ_KEY. */
enum { R_AUTO, R_US, R_EU, R_AU, R_NZ, R_AR, R_BR, R_JP, R_CN, R_KR, R_TH, R_N };
static const struct { const char *label; uint32_t freq; } REGIONS[R_N] = {
	{ "AUTO",       0u },
	{ "US 144.390", 14439000u },
	{ "EU 144.800", 14480000u },
	{ "AU 145.175", 14517500u },
	{ "NZ 144.575", 14457500u },
	{ "AR 144.930", 14493000u },
	{ "BR 145.570", 14557000u },
	{ "JP 144.660", 14466000u },
	{ "CN 144.640", 14464000u },
	{ "KR 144.620", 14462000u },
	{ "TH 145.525", 14552500u },
};

static AprsConf_t s_c;
static uint32_t   s_freq, s_freq_kept;   /* 10 Hz units, 0: the region's */
static uint32_t   s_old_freq;            /* the FREQ before editing the REGION row */
static uint8_t    s_old;                 /* a choice row's value before UP/DOWN, for EXIT */
static Vfo_t      s_vfo_was;
static Heard_t    s_heard[HEARD_N];
static uint8_t    s_n, s_sel, s_view, s_row, s_mode;
static bool       s_redraw;
static uint8_t    s_drawn = 0xFF;        /* the view drawn last: another one needs the whole screen */
static char       s_say[22];
static uint16_t   s_say_ms, s_stat_ms;
static uint32_t   s_beacon_ms;           /* until the next timed beacon */
static uint32_t s_last;                  /* gAppsUptimeMs when the timers last ran */
static bool     s_vmode;                 /* running as the main screen's mode (gAppMode) */
/* editing a text row */
static char       s_ed[8];
static uint8_t    s_ed_n;
static bool       s_ed_neg;
static TextEntry_t s_te;                 /* the call sign being typed, or a message */

/* messages (as TA1JS's UV-K5 firmware does them): one being written, the last ones to us */
#define INBOX_N  2u
#define TEXT_N   40u
#define ACK_MS   700u                    /* the other station's receiver needs a moment after its own transmission */
typedef struct {
	char     from[10], text[68], seq[6];
	uint32_t t;
	bool     read;
} Msg_t;
static Msg_t    s_in[INBOX_N];           /* newest first */
static uint8_t  s_in_n, s_read, s_mrow;  /* the one shown; the row: 0 TO, 1 TEXT, 2 SEND, then the messages */
static char     s_to[10], s_text[TEXT_N + 1u], s_typed[TEXT_N + 1u];
static uint8_t  s_m_seq, s_m_acked;      /* the number of the message sent; 0 not sent, 1 sent, 2 acknowledged, 3 rejected */
static bool     s_m_new = true;          /* changed since it was sent */
static char     s_ack_to[10], s_ack_seq[6];
static uint16_t s_ack_ms;                /* until an acknowledgement goes out; 0 = none waits */

/* BLE GPS position updates: the phone writes a line to the BLE serial link (BT_Init handler below); the fix is kept
 * in RAM only, the LAT/LON setting stays the static default in flash. */
#define GPS_RING 64u
static uint8_t  s_gps_ring[GPS_RING];
static uint8_t  s_gps_h, s_gps_t;        /* written by the BLE callback, read in the tick */
static bool     s_gps_ovf;               /* ring overflow: drop the partial line */
static bool     s_gps_line;              /* a line is being parsed */
static uint8_t  s_gps_type;              /* 1 $GPS, 2 $GPRMC, 3 $GPGGA */
static uint8_t  s_gps_field, s_gps_fln;
static char     s_gps_fl[13];            /* current field */
static int32_t  s_gps_flat, s_gps_flon;  /* parsed absolute values, 1/100 minute */
static uint8_t  s_gps_ns, s_gps_ew, s_gps_stat, s_gps_fq;
static bool     s_gps_haslat, s_gps_haslon;
static bool     s_gps_skip;              /* after '*' checksum: ignore until newline */
static uint32_t s_gps_rx_ms;             /* gAppsUptimeMs of the last received byte */
static bool     s_gps_ok;                /* a BLE fix is in RAM */
static int32_t  s_gps_lat, s_gps_lon;    /* 1/100 minute */
static uint32_t s_gps_ms;                /* gAppsUptimeMs of the last fix */

static uint8_t region_of_freq(void)       /* R_AUTO, a REGIONS index, or 0xFF custom */
{
	if (!s_freq)
		return R_AUTO;
	for (unsigned i = 1; i < R_N; i++)
		if (REGIONS[i].freq == s_freq)
			return (uint8_t)i;
	return 0xFFu;
}

static uint32_t aprs_freq(void)          /* 10 Hz units */
{
	if (s_freq)
		return s_freq;
	switch (TXLOCK_Region()) {
	case REGION_US: return 14439000u;
	case REGION_AU: return 14517500u;
	default:        return 14480000u;
	}
}

static const StorageFeature_t *store(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);

	return st && st->size >= sizeof *st ? st : 0;
}

static bool miles(void)
{
	uint8_t r = region_of_freq();

	if (r == 0xFFu)                      /* a typed frequency: the radio's region decides */
		return TXLOCK_Region() == REGION_US;
	return r == R_AUTO ? TXLOCK_Region() == REGION_US : r == R_US;
}

static uint32_t every_ms(void) { return (uint32_t)s_c.every * 600000u; }

static bool have_pos(void) { return s_gps_ok || s_c.lat || s_c.lon; }

static int32_t my_lat(void) { return s_gps_ok ? s_gps_lat : s_c.lat; }
static int32_t my_lon(void) { return s_gps_ok ? s_gps_lon : s_c.lon; }

static bool same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

static void say(const char *t);

/* ------------------------------------------------------- BLE GPS $GPS / $GPRMC / $GPGGA parser */
/* Decimal degrees (signed) -> 1/100 minute (1 degree = 6000 units), no float. */
static bool gps_parse_dec(const char *s, int32_t max, int32_t *out)
{
	bool neg = false;
	uint32_t whole = 0, frac = 0, scale = 1;
	unsigned nw = 0, nf = 0;

	if (*s == '+' || *s == '-') {
		neg = *s == '-';
		s++;
	}
	if (!*s)
		return false;
	while (*s >= '0' && *s <= '9') {
		if (nw >= 3u)
			return false;
		whole = whole * 10u + (uint32_t)(*s - '0');
		nw++;
		s++;
	}
	if (*s == '.') {
		s++;
		while (*s >= '0' && *s <= '9') {
			if (nf < 5u) {
				frac = frac * 10u + (uint32_t)(*s - '0');
				scale *= 10u;
				nf++;
			}
			s++;
		}
		if (!nf)
			return false;
	}
	if (*s || (!nw && !nf))
		return false;
	{
		uint32_t u = whole * 6000u + (nf ? (frac * 6000u + scale / 2u) / scale : 0u);

		if (u > (uint32_t)max)
			return false;
		*out = neg ? -(int32_t)u : (int32_t)u;
	}
	return true;
}

/* NMEA ddmm.mmmm / dddmm.mmmm (no hemisphere) -> 1/100 minute; minutes must be < 60. */
static bool gps_parse_ddmm(const char *s, unsigned deg_digits, int32_t max, int32_t *out)
{
	uint32_t whole = 0;
	unsigned nd = 0, hund = 0;

	while (*s >= '0' && *s <= '9') {
		if (nd >= deg_digits + 2u)
			return false;
		whole = whole * 10u + (uint32_t)(*s - '0');
		nd++;
		s++;
	}
	if (nd != deg_digits + 2u)
		return false;
	{
		uint32_t deg = whole / 100u, min = whole % 100u;

		if (min >= 60u)
			return false;
		if (*s == '.') {
			unsigned d[3] = { 0, 0, 0 }, n = 0;

			s++;
			while (*s >= '0' && *s <= '9') {
				if (n < 3u)
					d[n] = (unsigned)(*s - '0');
				n++;
				s++;
			}
			if (!n)
				return false;
			hund = d[0] * 10u + (n >= 2u ? d[1] : 0u);
			if (n >= 3u && d[2] >= 5u)
				hund++;
		}
		if (*s)
			return false;
		if (hund >= 100u) {
			hund = 0;
			if (++min >= 60u) {
				min = 0;
				if (++deg > 180u)
					return false;
			}
		}
		{
			uint32_t u = deg * 6000u + min * 100u + hund;

			if (u > (uint32_t)max)
				return false;
			*out = (int32_t)u;
		}
	}
	return true;
}

static void gps_field_end(void)
{
	s_gps_fl[s_gps_fln] = 0;
	if (s_gps_field == 0) {
		if (same(s_gps_fl, "$GPS"))
			s_gps_type = 1;
		else if (same(s_gps_fl, "$GPRMC"))
			s_gps_type = 2;
		else if (same(s_gps_fl, "$GPGGA"))
			s_gps_type = 3;
		else
			s_gps_type = 0;
	} else if (s_gps_type == 1u) {
		if (s_gps_field == 1)
			s_gps_haslat = gps_parse_dec(s_gps_fl, APRS_LAT_MAX, &s_gps_flat);
		else if (s_gps_field == 2)
			s_gps_haslon = gps_parse_dec(s_gps_fl, APRS_LON_MAX, &s_gps_flon);
	} else if (s_gps_type == 2u) {
		if (s_gps_field == 2)
			s_gps_stat = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 3)
			s_gps_haslat = gps_parse_ddmm(s_gps_fl, 2u, APRS_LAT_MAX, &s_gps_flat);
		else if (s_gps_field == 4)
			s_gps_ns = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 5)
			s_gps_haslon = gps_parse_ddmm(s_gps_fl, 3u, APRS_LON_MAX, &s_gps_flon);
		else if (s_gps_field == 6)
			s_gps_ew = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
	} else if (s_gps_type == 3u) {
		if (s_gps_field == 2)
			s_gps_haslat = gps_parse_ddmm(s_gps_fl, 2u, APRS_LAT_MAX, &s_gps_flat);
		else if (s_gps_field == 3)
			s_gps_ns = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 4)
			s_gps_haslon = gps_parse_ddmm(s_gps_fl, 3u, APRS_LON_MAX, &s_gps_flon);
		else if (s_gps_field == 5)
			s_gps_ew = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
		else if (s_gps_field == 6)
			s_gps_fq = s_gps_fln ? (uint8_t)s_gps_fl[0] : 0;
	}
}

static void gps_line_end(void)
{
	bool ok = false;
	int32_t lat = 0, lon = 0;

	if (s_gps_type == 1u) {
		if (s_gps_haslat && s_gps_haslon) {
			lat = s_gps_flat;
			lon = s_gps_flon;
			ok = true;
		}
	} else if (s_gps_type == 2u || s_gps_type == 3u) {
		bool fix = s_gps_type == 2u ? s_gps_stat == 'A' : s_gps_fq >= '1' && s_gps_fq <= '8';

		if (fix && s_gps_haslat && s_gps_haslon
		    && (s_gps_ns == 'N' || s_gps_ns == 'S') && (s_gps_ew == 'E' || s_gps_ew == 'W')) {
			lat = s_gps_ns == 'S' ? -s_gps_flat : s_gps_flat;
			lon = s_gps_ew == 'W' ? -s_gps_flon : s_gps_flon;
			ok = true;
		}
	}
	if (ok) {
		s_gps_lat = lat;
		s_gps_lon = lon;
		s_gps_ms = gAppsUptimeMs;
		s_gps_ok = true;
		if (s_vmode)
			say("GPS UPDATED");      /* on the main screen: the mode has no list to show the age */
		else
			s_redraw = true;
	}
	s_gps_line = false;
	s_gps_skip = false;
}

static void gps_byte(uint8_t c)
{
	if (c == '$') {                      /* a new sentence: resynchronise */
		s_gps_line = true;
		s_gps_type = 0;
		s_gps_field = 0;
		s_gps_fl[0] = '$';
		s_gps_fln = 1;
		s_gps_haslat = s_gps_haslon = false;
		s_gps_ns = s_gps_ew = s_gps_stat = s_gps_fq = 0;
		s_gps_flat = s_gps_flon = 0;
		s_gps_skip = false;
		return;
	}
	if (!s_gps_line)
		return;
	if (c == '\r')
		return;
	if (c == '\n') {
		if (!s_gps_skip && s_gps_fln)
			gps_field_end();
		gps_line_end();
		return;
	}
	if (c == '*') {
		if (!s_gps_skip && s_gps_fln)
			gps_field_end();
		s_gps_skip = true;
		return;
	}
	if (s_gps_skip)
		return;
	if (c == ',') {
		gps_field_end();
		s_gps_field++;
		s_gps_fln = 0;
		return;
	}
	if (s_gps_fln < sizeof s_gps_fl - 1u)
		s_gps_fl[s_gps_fln++] = (char)c;
}

static void gps_rx_cb(const uint8_t *d, uint16_t n)
{
	for (uint16_t i = 0; i < n; i++) {
		uint8_t h = (uint8_t)((s_gps_h + 1u) & (GPS_RING - 1u));

		if (h == s_gps_t) {
			s_gps_ovf = true;
			continue;
		}
		s_gps_ring[s_gps_h] = d[i];
		s_gps_h = h;
	}
	s_gps_rx_ms = gAppsUptimeMs;
}

static void gps_clear(void)
{
	s_gps_h = s_gps_t = 0;
	s_gps_ovf = false;
	s_gps_line = false;
	s_gps_type = s_gps_field = s_gps_fln = 0;
	s_gps_fl[0] = 0;
	s_gps_haslat = s_gps_haslon = false;
	s_gps_ns = s_gps_ew = s_gps_stat = s_gps_fq = 0;
	s_gps_flat = s_gps_flon = 0;
	s_gps_skip = false;
}

static void gps_poll(void)
{
	if (!BT_IsAvailable())
		return;
	BT_Init(gps_rx_cb);                  /* also re-takes the handler from the core monitor */
	if (s_gps_ovf)
		gps_clear();
	while (s_gps_t != s_gps_h) {
		uint8_t c = s_gps_ring[s_gps_t];

		s_gps_t = (uint8_t)((s_gps_t + 1u) & (GPS_RING - 1u));
		gps_byte(c);
	}
	/* A "$GPS,lat,lon" without the trailing newline (an intent client): commit once the line has gone idle. */
	if (s_gps_line && s_gps_type == 1u && s_gps_field >= 2u && s_gps_fln
	    && gAppsUptimeMs - s_gps_rx_ms >= 200u) {
		gps_field_end();
		gps_line_end();
	}
}

static void gps_stop(void)
{
	if (BT_IsAvailable())
		BT_Init(0);
	gps_clear();
}

static unsigned unread(void)
{
	unsigned n = 0;
	for (unsigned i = 0; i < s_in_n; i++)
		n += !s_in[i].read;
	return n;
}

static bool for_me(const AprsHeard_t *h)  /* kind "MSG ME" */
{
	return h->kind[0] == 'M' && h->kind[1] == 'S' && h->kind[4] == 'M';
}

static void say(const char *t)
{
	unsigned i = 0;

	if (s_vmode) {                        /* as a mode: on the main screen */
		APP_ModeSay(t, COLOR_WARN);
		return;
	}
	while (t[i] && i < sizeof s_say - 1u) {
		s_say[i] = t[i];
		i++;
	}
	s_say[i] = 0;
	s_say_ms = SAY_MS;
	s_redraw = true;
}

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }

static char *pad(char *o, char *start, unsigned w) { while ((unsigned)(o - start) < w) *o++ = ' '; *o = 0; return o; }

/* "12.3" / "123" tenths of km or mi */
static char *dist_text(char *o, uint32_t d)
{
	if (d < 1000u) {
		o = APPS_PutInt(o, (int)(d / 10u));
		*o++ = '.';
		*o++ = (char)('0' + d % 10u);
		*o = 0;
		return o;
	}
	return APPS_PutInt(o, (int)(d / 10u > 9999u ? 9999u : d / 10u));
}

static char *age_text(char *o, uint32_t ms)
{
	uint32_t s = ms / 1000u;
	if (s < 60u) { o = APPS_PutInt(o, (int)s); *o++ = 'S'; }
	else if (s < 3600u) { o = APPS_PutInt(o, (int)(s / 60u)); *o++ = 'M'; }
	else { o = APPS_PutInt(o, (int)(s / 3600u)); *o++ = 'H'; }
	*o = 0;
	return o;
}

/* ------------------------------------------------------------------ drawing */
static void line(uint8_t y, const char *t, uint16_t fg)
{
	UI_PrintPadded(t, 2, y, fg, COLOR_BG, 21);
}

static void bottom(const char *hint)
{
	line(118, s_say_ms ? s_say : hint, s_say_ms ? COLOR_WARN : COLOR_DIM);
}

static void title(void)
{
	char f[12];

	APPS_FormatMhz(f, aprs_freq());
	UI_TitleBar(s_view >= V_SET ? "APRS SET" : s_view >= V_MSG ? "APRS MESSAGE" : "APRS", s_view >= V_MSG && s_view < V_SET ? "" : f);
}

/* The list: how many were heard, then a row each: call, what it sent, how far (or how long ago).
 * The row UP/DOWN are on is filled. */
#define LIST_Y(r)   ((uint8_t)(30u + 12u * (r)))

static void draw_list(void)
{
	char b[24], *o;

	if (!s_n)
		put(b, "LISTENING");
	else
		put(APPS_PutInt(b, s_n), s_n == 1u ? " STATION" : " STATIONS");
	UI_PrintPadded(b, 4, 16, COLOR_RX, COLOR_BG, 20);
	ST7735S_FillRect(0, 27, LCD_WIDTH, 1, COLOR_FAINT);
	for (unsigned r = 0; r < HEARD_N; r++) {
		bool on = r < s_n && r == s_sel;
		uint16_t bg = on ? COLOR_ACCENT : COLOR_BG;
		const Heard_t *e = &s_heard[r];

		for (o = b; o < b + 21; o++)
			*o = ' ';
		b[21] = 0;
		if (r < s_n) {
			char v[12];
			unsigned n = 0;

			for (unsigned k = 0; k < 9u && e->h.from[k]; k++)
				b[k] = e->h.from[k];
			for (unsigned k = 0; k < 5u && e->h.kind[k]; k++)
				b[10u + k] = e->h.kind[k];
			if (e->h.has_pos && have_pos()) {
				o = dist_text(v, APRS_Distance(my_lat(), my_lon(), e->h.lat, e->h.lon, miles(), 0));
				put(o, miles() ? "MI" : "KM");
			} else
				age_text(v, gAppsUptimeMs - e->t);
			while (v[n])
				n++;
			for (unsigned k = 0; k < n && k < 6u; k++)    /* at the right */
				b[21u - n + k] = v[k];
		}
		ST7735S_FillRect(0, LIST_Y(r), LCD_WIDTH, 2, bg);
		ST7735S_FillRect(0, (uint8_t)(LIST_Y(r) + 2u), 2, 9, bg);
		UI_PrintPadded(b, 2, (uint8_t)(LIST_Y(r) + 2u),
		               on ? COLOR_TEXT : r < s_n && for_me(&e->h) ? COLOR_WARN : COLOR_TEXT, bg, 21);
		ST7735S_FillRect(0, (uint8_t)(LIST_Y(r) + 9u), LCD_WIDTH, 2, bg);
	}
	if (unread()) {
		put(APPS_PutInt(put(b, "2: "), (int)unread()), " NEW MESSAGE");
		bottom(b);
	} else {
		o = APRS_CallText(b, &s_c);
		if (s_gps_ok) {
			o = put(o, " GPS ");
			age_text(o, gAppsUptimeMs - s_gps_ms);
		}
		bottom(b);
	}
}

static void text_rows(const char *t, unsigned r, uint16_t fg);

static void draw_detail(void)
{
	const Heard_t *e = &s_heard[s_sel];
	char b[24], *o;
	const char *t = e->h.text;

	o = put(b, e->h.from);
	*o++ = ' ';
	o = age_text(o, gAppsUptimeMs - e->t);
	o = put(o, " AGO");
	if (e->count > 1u) {
		o = put(o, " X");
		APPS_PutInt(o, e->count);
	}
	line(15, b, COLOR_TEXT);
	o = put(b, e->h.kind);
	if (e->h.sym) {
		o = put(o, " ICON ");
		*o++ = e->h.sym_table;
		*o++ = e->h.sym;
		*o = 0;
	}
	line(ROW_Y(0), b, COLOR_INFO);
	if (e->h.has_pos) {
		o = put(b, "LAT ");
		APRS_LatText(o, e->h.lat);
		line(ROW_Y(1), b, COLOR_TEXT);
		o = put(b, "LON ");
		APRS_LonText(o, e->h.lon);
		line(ROW_Y(2), b, COLOR_TEXT);
		if (have_pos()) {
			uint16_t brg;
			uint32_t d = APRS_Distance(my_lat(), my_lon(), e->h.lat, e->h.lon, miles(), &brg);
			o = dist_text(b, d);
			o = put(o, miles() ? " MI  BRG " : " KM  BRG ");
			APPS_PutInt(o, brg);
			line(ROW_Y(3), b, COLOR_TEXT);
		} else
			line(ROW_Y(3), "", COLOR_TEXT);
	} else
		for (unsigned r = 1; r < 4; r++)
			line(ROW_Y(r), "", COLOR_TEXT);
	text_rows(t, 4, COLOR_DIM);
	bottom("EXIT BACK  2 MESSAGE");
}

/* text over lines from row r on; the rest of them to row 7 blank */
static void text_rows(const char *t, unsigned r, uint16_t fg)
{
	char b[24];

	for (; r < 8u; r++) {
		unsigned k = 0;
		while (*t && k < 21u)
			b[k++] = *t++;
		b[k] = 0;
		line(ROW_Y(r), b, fg);
	}
}

static void draw_msg(void)
{
	static const char *const STATE[4] = { "", "SENT, NO ANSWER YET", "IT WAS RECEIVED", "IT WAS REFUSED" };
	char b[24], *o;

	line(15, STATE[s_m_acked], s_m_acked == 2u ? COLOR_INFO : COLOR_DIM);
	o = put(b, "TO   ");
	if (s_view == V_TYPE && s_mrow == 0)
		TEXT_Line(&s_te, o, 12);
	else
		put(o, s_to[0] ? s_to : "-");
	line(ROW_Y(0), b, s_mrow == 0 ? (s_view == V_TYPE ? COLOR_WARN : COLOR_ACCENT) : COLOR_TEXT);
	o = put(b, "TEXT ");
	if (s_view == V_TYPE && s_mrow == 1)
		TEXT_Line(&s_te, o, 16);
	else {
		unsigned n = 0;
		while (s_text[n])
			n++;
		put(o, n ? s_text + (n > 16u ? n - 16u : 0u) : "-");
	}
	line(ROW_Y(1), b, s_mrow == 1 ? (s_view == V_TYPE ? COLOR_WARN : COLOR_ACCENT) : COLOR_TEXT);
	line(ROW_Y(2), "SEND", s_mrow == 2 ? COLOR_ACCENT : COLOR_TEXT);
	line(ROW_Y(3), s_in_n ? "RECEIVED" : "NOTHING RECEIVED", COLOR_DIM);
	for (unsigned i = 0; i < 4u; i++) {
		b[0] = 0;
		if (i < s_in_n) {
			unsigned k;
			const char *t = s_in[i].text;
			o = put(b, s_in[i].from);
			*o++ = ' ';
			for (k = (unsigned)(o - b); k < 21u && *t; k++)
				b[k] = *t++;
			b[k] = 0;
		}
		line(ROW_Y(4u + i), b, s_mrow == 3u + i && i < s_in_n ? COLOR_ACCENT : i < s_in_n && !s_in[i].read ? COLOR_WARN : COLOR_TEXT);
	}
	if (s_view == V_TYPE) {
		o = put(b, TEXT_ModeName(&s_te));
		put(o, " F  * DEL  MENU OK");
		bottom(b);
	} else
		bottom(s_mrow == 2 ? "MENU SEND  EXIT BACK" : s_mrow > 2 ? "MENU READ  EXIT BACK" : "MENU EDIT  EXIT BACK");
}

static void draw_read(void)
{
	const Msg_t *m = &s_in[s_read];
	char b[24], *o = put(b, m->from);

	*o++ = ' ';
	put(age_text(o, gAppsUptimeMs - m->t), " AGO");
	line(15, b, COLOR_INFO);
	line(ROW_Y(0), "", COLOR_TEXT);
	text_rows(m->text, 1, COLOR_TEXT);
	bottom("MENU ANSWER EXIT BACK");
}

static const char *const MODE_NAME[2] = { "1200/2200", "1200/2400" };
static const char *const EVERY_NAME[4] = { "OFF", "10 MIN", "20 MIN", "30 MIN" };

static void set_value(char *o, unsigned row)
{
	switch (row) {
	case S_FREQ:
		APPS_FormatMhz(o, aprs_freq());
		while (*o == ' ' || (*o && o[1]))
			o++;
		if (!s_freq)
			put(o + 1, " AUTO");
		break;
	case S_REGION: {
		uint8_t r = region_of_freq();

		if (r == R_AUTO) {
			o = put(o, "AUTO ");
			put(o, TXLOCK_RegionName(TXLOCK_Region()));
		} else if (r == 0xFFu)
			put(o, "CUSTOM");
		else
			put(o, REGIONS[r].label);
		break;
	}
	case S_CALL:   put(o, s_c.call[0] ? s_c.call : "NOT SET"); break;
	case S_SSID:   APPS_PutInt(o, s_c.ssid); break;
	case S_ICON:   put(o, APRS_IconName(s_c.icon)); break;
	case S_LAT:    APRS_LatText(o, s_c.lat); break;
	case S_LON:    APRS_LonText(o, s_c.lon); break;
	case S_BEACON: put(o, EVERY_NAME[s_c.every & 3u]); break;
	default:       put(o, MODE_NAME[s_mode]); break;
	}
}

/* the row being typed: "41 42.8_ N" */
static void edit_value(char *o, unsigned row)
{
	if (row == S_CALL) {
		TEXT_Line(&s_te, o, 7);
		while (*o)
			o++;
		*o++ = ' ';
		for (const char *m = TEXT_ModeName(&s_te); *m; )
			*o++ = *m++;
		*o = 0;
		return;
	}
	if (row == S_FREQ) {                 /* "144.3__" */
		for (unsigned k = 0; k < 6u; k++) {
			if (k == 3u)
				*o++ = '.';
			*o++ = k < s_ed_n ? s_ed[k] : '_';
		}
		*o = 0;
		return;
	}
	if (row != S_LAT && row != S_LON) {  /* a choice: UP/DOWN change it */
		set_value(o, row);
		return;
	}
	{
		unsigned dd = row == S_LAT ? 2u : 3u;
		for (unsigned k = 0; k < dd + 3u; k++) {
			if (k == dd || k == dd + 2u)
				*o++ = k == dd ? ' ' : '.';
			*o++ = k < s_ed_n ? s_ed[k] : '_';
		}
		*o++ = ' ';
		*o++ = row == S_LAT ? (s_ed_neg ? 'S' : 'N') : (s_ed_neg ? 'W' : 'E');
		*o = 0;
	}
}

static void draw_set(void)
{
	static const char *const LABEL[S_N] = { "FREQ", "REGION", "CALL", "SSID", "ICON", "LAT", "LON", "BEACON", "RX MODE" };

	title();                             /* the frequency in the title follows FREQ/REGION edits */
	for (unsigned r = 0; r < S_N; r++) {
		char b[24], *o = put(b, LABEL[r]);
		uint16_t bg = r != s_row ? COLOR_BG : s_view == V_EDIT ? COLOR_WARN : COLOR_ACCENT;
		uint16_t fg = r == s_row && s_view == V_EDIT ? COLOR_BG : COLOR_TEXT;
		uint8_t y = (uint8_t)(15u + 11u * r);

		o = pad(o, b, 8);
		if (s_view == V_EDIT && r == s_row)
			edit_value(o, r);
		else
			set_value(o, r);
		ST7735S_FillRect(0, y, LCD_WIDTH, 11, bg);
		UI_PrintString(b, 2, (uint8_t)(y + 2u), fg, bg, 1);
	}
	if (s_view != V_EDIT)
		bottom("MENU PICK  EXIT DONE");
	else if (s_row == S_CALL)
		bottom("F 123/ABC * DEL MENU");
	else if (s_row == S_FREQ || s_row == S_LAT || s_row == S_LON)
		bottom("TYPE, THEN MENU");
	else
		bottom("UP/DN, THEN MENU");
}

static void draw(bool full)
{
	if (full) {                           /* the screen it opens on (the menu) is still there: clear it */
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		title();
	}
	if (s_view == V_LIST)
		draw_list();
	else if (s_view == V_DETAIL)
		draw_detail();
	else if (s_view == V_MSG || s_view == V_TYPE)
		draw_msg();
	else if (s_view == V_READ)
		draw_read();
	else
		draw_set();
}

/* ------------------------------------------------------------------ sending */
/* Workaround for NRFB 1.0.26 (BK4819 0x4829): RADIO_SendAfsk calls
 * BK4819_TxMonitor(true), whose REG_48 = 0xB8A2 write kills the tone
 * modulation on the air. RADIO_TxTone(17, false) takes the same single-tone
 * TxToneMode path with the monitor off; key Bell 202 1200/2200 at 1200 baud
 * directly on REG_71/REG_72 with the core's HDLC/NRZI and pacing rules. */
#define AFSK_MARK_HZ  1200u
#define AFSK_SPACE_HZ 2200u

static uint16_t tx_tone_word(uint16_t hz)
{
	return (uint16_t)(((uint32_t)hz * 1032444u + 50000u) / 100000u);
}

static void aprs_tx_start(Ax25Tx_t *t, const uint8_t *frame, unsigned len, unsigned pre, unsigned post)
{
	t->p = frame;
	t->n = (uint16_t)len;
	t->i = 0;
	t->pre = (uint16_t)(pre ? pre : 1u);
	t->post = (uint16_t)(post ? post : 1u);
	t->bit = 8;
	t->ones = 0;
	t->flag = t->stuff = t->done = false;
	t->level = true;
}

static int aprs_tx_next(Ax25Tx_t *t)
{
	int b;

	if (t->stuff) {
		t->stuff = false;
		t->ones = 0;
		b = 0;
	} else {
		if (t->bit >= 8u) {
			if (t->pre) {
				t->pre--;
				t->byte = 0x7Eu;
				t->flag = true;
			} else if (t->i < t->n) {
				t->byte = t->p[t->i++];
				t->flag = false;
			} else if (t->post) {
				t->post--;
				t->byte = 0x7Eu;
				t->flag = true;
			} else {
				t->done = true;
				return -1;
			}
			t->bit = 0;
		}
		b = t->byte >> t->bit++ & 1;
		if (t->flag)
			t->ones = 0;
		else if (b) {
			if (++t->ones == 5u)
				t->stuff = true;
		} else
			t->ones = 0;
	}
	if (!b)
		t->level = !t->level;
	return t->level ? 1 : 0;
}

static bool send_afsk(const uint8_t *frame, unsigned len, unsigned pre)
{
	Ax25Tx_t t;
	const uint16_t mark = tx_tone_word(AFSK_MARK_HZ), space = tx_tone_word(AFSK_SPACE_HZ);
	uint32_t t0, tps = SYSTEM_TicksPerSec(), k = 0;
	int lv;

	if (!RADIO_TxTone(17, false))
		return false;
	aprs_tx_start(&t, frame, len, pre, 3u);
	t0 = SYSTEM_Raw();
	while ((lv = aprs_tx_next(&t)) >= 0) {
		BK4819_WriteRegister(0x71, lv ? mark : space);
		BK4819_WriteRegister(0x72, 0);
		k++;
		while (SYSTEM_Raw() - t0 < k * (tps / 8u) / 150u)  /* k / 1200 s */
			;
		if (!(k & 63u))
			SYSTEM_WatchdogClear();
	}
	RADIO_TxToneOff();
	return true;
}

/* on the air now, through the usual transmit checks; done: what to say then (0: nothing, nor why not) */
static bool tx_frame(const uint8_t *f, unsigned n, const char *done)
{
	uint16_t tone = gVfo.tx_tone;        /* as a mode: the side's own VFO, but no tone or PTT ID over the packet */
	uint8_t  pid = gVfo.ptt_id;
	bool ok;

	FSKRX_Stop();
	gVfo.tx_tone = 0;
	gVfo.ptt_id = 0;
	ok = RADIO_StartTx();
	if (ok) {
		if (!s_vmode)
			line(118, "SENDING...", COLOR_TX);
		(void)send_afsk(f, n, PRE_FLAGS);
		RADIO_EndTx();
	}
	gVfo.tx_tone = tone;
	gVfo.ptt_id = pid;
	FSKRX_Start(s_mode);
	if (!ok) {
		const char *why = RADIO_TxRefusal();
		if (done)
			say(why ? why : "TX REFUSED");
		return false;
	}
	if (done)
		say(done);
	s_redraw = true;
	return true;
}

static void send_beacon(void)
{
	uint8_t f[128];
	AprsConf_t c = s_c;
	unsigned n;

	if (s_gps_ok) {
		c.lat = s_gps_lat;
		c.lon = s_gps_lon;
	}
	n = APRS_BuildBeacon(&c, f, sizeof f);
	s_beacon_ms = every_ms();
	if (!n)
		say("NO CALL SIGN SET");
	else
		tx_frame(f, n, "BEACON SENT");
}

/* The message. A new one gets the next number; the same one again keeps it, so the other station knows it already. */
static void send_message(void)
{
	uint8_t f[160];
	unsigned n;
	char seq[3];

	if (s_m_new || !s_m_seq) {
		s_m_new = false;
		s_m_acked = 0;
		s_m_seq = (uint8_t)(s_m_seq % 99u + 1u);
	}
	seq[0] = (char)('0' + s_m_seq / 10u);
	seq[1] = (char)('0' + s_m_seq % 10u);
	seq[2] = 0;
	n = APRS_BuildMessage(&s_c, s_to, s_text, seq, f, sizeof f);
	if (!n)
		say(!s_c.call[0] ? "NO CALL SIGN SET" : !s_text[0] ? "NO TEXT" : "NOT A CALL SIGN");
	else if (tx_frame(f, n, "SENT"))
		s_m_acked = 1;
}

static void send_ack(void)
{
	uint8_t f[160];
	char t[10], *o = put(t, "ack");
	unsigned n;

	put(o, s_ack_seq);
	n = APRS_BuildMessage(&s_c, s_ack_to, t, "", f, sizeof f);
	if (n)
		tx_frame(f, n, 0);
}

/* ------------------------------------------------------------------ messages */
static void reply_to(const char *call)
{
	if (!same(s_to, call)) {
		put(s_to, call);
		s_m_new = true;
		s_m_acked = 0;
	}
}

static void type_start(void)
{
	put(s_typed, s_mrow ? s_text : s_to);
	TEXT_Start(&s_te, s_typed, s_mrow ? TEXT_N : 9u, s_mrow ? TEXT_FREE : TEXT_CALL);
	s_view = V_TYPE;
}

static void type_key(KEY_Code_t k)
{
	TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);

	if (r == TEXT_EDITING)
		return;
	s_view = V_MSG;
	if (r == TEXT_CANCEL || same(s_typed, s_mrow ? s_text : s_to))
		return;
	put(s_mrow ? s_text : s_to, s_typed);
	s_m_new = true;
	s_m_acked = 0;
	if (s_mrow < 2u)
		s_mrow++;                        /* TO, TEXT, SEND: MENU goes on */
}

static void read_message(uint8_t i)
{
	s_read = i;
	s_in[i].read = true;
	s_view = V_READ;
}

/* a message or an answer to us */
static void message(const AprsHeard_t *h)
{
	char seq[3] = { (char)('0' + s_m_seq / 10u), (char)('0' + s_m_seq % 10u), 0 };
	unsigned i;

	if (h->kind[0] != 'M') {             /* ACK, REJ: of the one just sent, by the station it went to */
		if (s_m_acked && same(h->from, s_to) && same(h->seq, seq)) {
			s_m_acked = h->kind[0] == 'A' ? 2u : 3u;
			say(h->kind[0] == 'A' ? "MESSAGE RECEIVED" : "MESSAGE REFUSED");
			RADIO_Beep(1500, 60);
		}
		return;
	}
	if (h->seq[0]) {                     /* each copy is acknowledged: our last one may have been lost */
		put(s_ack_to, h->from);
		put(s_ack_seq, h->seq);
		s_ack_ms = ACK_MS;
	}
	for (i = 0; i < s_in_n; i++)
		if (same(s_in[i].from, h->from) && same(s_in[i].seq, h->seq) && same(s_in[i].text, h->text))
			return;                      /* heard already (a digipeater's copy, or sent again) */
	if (s_in_n < INBOX_N)
		s_in_n++;
	for (i = s_in_n - 1u; i; i--)
		s_in[i] = s_in[i - 1u];
	put(s_in[0].from, h->from);
	put(s_in[0].text, h->text);
	put(s_in[0].seq, h->seq);
	s_in[0].t = gAppsUptimeMs;
	s_in[0].read = false;
	if (s_view == V_READ)
		s_read++;                        /* the one on the screen moved down */
	if (s_read >= INBOX_N)
		read_message(0);
	if (s_mrow > 2u && s_mrow < 2u + s_in_n)
		s_mrow++;
	if (s_vmode) {                       /* the main screen: who, and the envelope; read when the app is opened */
		char b[22];
		put(put(b, "MSG FROM "), h->from);
		APP_ModeSay(b, COLOR_WARN);
		APP_Notify();
	} else {
		if (s_view == V_LIST || s_view == V_DETAIL)
			read_message(0);             /* shown at once, unless something is being written or set */
		say("MESSAGE FOR YOU");
	}
	RADIO_Beep(1500, 120);
}

/* As a mode: a station heard (not again within DUP_MS) on the main screen: "W1AW-9 12.3MI NE", or what it is */
static void pop(const Heard_t *e)
{
	static const char DIR[] = "N\0\0NE\0E\0\0SE\0S\0\0SW\0W\0\0NW";   /* 3 bytes each: no table of pointers */
	char b[24], *o = put(b, e->h.from);

	*o++ = ' ';
	*o = 0;
	if (e->h.has_pos && have_pos()) {
		uint16_t brg;
		o = dist_text(o, APRS_Distance(my_lat(), my_lon(), e->h.lat, e->h.lon, miles(), &brg));
		o = put(o, miles() ? "MI " : "KM ");
		put(o, &DIR[(unsigned)((brg + 22u) / 45u) % 8u * 3u]);
	} else
		put(o, e->h.kind);
	APP_ModeSay(b, COLOR_INFO);
}

/* ------------------------------------------------------------------ receiving */
static void heard(const uint8_t *frame, unsigned len)
{
	static char text[200];
	char me[10];
	AprsHeard_t h;

	if (!AX25_ToText(frame, len, text, sizeof text))
		return;
	MON_Event("aprs", text);
	APRS_CallText(me, &s_c);
	if (!APRS_Describe(text, me, &h))
		return;
	if (for_me(&h) || h.kind[0] == 'R' || (h.kind[0] == 'A' && h.kind[1] == 'C'))
		message(&h);
	for (unsigned i = 0; i < s_n; i++) {  /* heard before: to the top */
		Heard_t e = s_heard[i];
		bool same = true;
		for (unsigned k = 0; same && (e.h.from[k] || h.from[k]); k++)
			same = e.h.from[k] == h.from[k];
		if (!same)
			continue;
		if (gAppsUptimeMs - e.t < DUP_MS && e.count < 255u)
			e.count++;
		else
			e.count = 1;
		e.h = h;
		e.t = gAppsUptimeMs;
		for (unsigned j = i; j; j--)
			s_heard[j] = s_heard[j - 1];
		s_heard[0] = e;
		if (s_vmode && e.count == 1u && !for_me(&h))
			pop(&e);
		s_redraw = true;
		return;
	}
	for (unsigned j = (s_n < HEARD_N ? s_n : HEARD_N - 1u); j; j--)
		s_heard[j] = s_heard[j - 1];
	s_heard[0].h = h;
	s_heard[0].t = gAppsUptimeMs;
	s_heard[0].count = 1;
	if (s_n < HEARD_N)
		s_n++;
	if (s_view == V_LIST)
		s_sel = 0;
	if (!for_me(&h)) {
		RADIO_Beep(1000, 60);
		if (s_vmode)
			pop(&s_heard[0]);
	}
	s_redraw = true;
}

/* The acknowledgement and the timed beacon, both only when nobody else is on the channel. beacon: it may go now (the app:
 * only on the list, not while something is typed) */
static void timers(bool beacon)
{
	uint32_t dt = gAppsUptimeMs - s_last;

	s_last = gAppsUptimeMs;
	if (s_ack_ms) {
		if (s_ack_ms > dt)
			s_ack_ms = (uint16_t)(s_ack_ms - dt);
		else if (RADIO_Carrier())
			s_ack_ms = 1;                /* again next time */
		else {
			s_ack_ms = 0;
			send_ack();
		}
	}
	if (beacon && s_c.every && s_c.call[0]) {
		if (s_beacon_ms > dt)
			s_beacon_ms -= dt;
		else if (RADIO_Carrier())
			s_beacon_ms = 0;
		else
			send_beacon();
	}
}

/* ------------------------------------------------------------------ as a mode of the main screen */
/* The system enters the app with gAppMode set (the main screen's frequency, already tuned) and leaves it at once; it goes on
 * here in the background. Ended (tick(false)) when another app opens or the side, its mode or frequency changes; the
 * radio's own settings back with RADIO_Apply. This app's RAM stays as it is, so the list is here when the app opens. */
static void vm_regs(void)               /* a data band: the chip's own sound down; again after the radio sets it */
{
	uint16_t r = BK4819_ReadRegister(0x48);

	if (r & 0xFu)
		BK4819_WriteRegister(0x48, (uint16_t)(r & ~0xFu));
}

static void vm_end(void)
{
	if (!s_vmode)
		return;
	gps_stop();
	FSKRX_Stop();
	RADIO_Apply();
	s_vmode = false;
}

static void vm_tick(bool run)
{
	const uint8_t *f;
	unsigned n;

	if (!run) {
		vm_end();
		return;
	}
	gps_poll();
	if ((n = FSKRX_Poll(&f)) != 0)
		heard(f, n);
	timers(true);
	vm_regs();                           /* one register read a tick */
}

/* the settings, the receiver and the timers: as the app (fresh = the beacon timer from the start) or as a mode */
static void start(bool fresh)
{
	uint8_t p[APRS_PACK_LEN];

	APP_AprsConf(p);
	APRS_Unpack(p, &s_c);
	if (fresh || !s_beacon_ms || s_beacon_ms > every_ms())
		s_beacon_ms = every_ms();        /* as a mode: kept while it stops and starts again */
	s_last = gAppsUptimeMs;
	FSKRX_Start(s_mode);
}

static void vm_start(void)
{
	vm_regs();
	start(false);
	gps_clear();
	s_vmode = true;
}

/* ------------------------------------------------------------------ editing */
/* a choice row's value, and one step of it (by = 0: only read) */
static uint8_t choice(int by)
{
	switch (s_row) {
	case S_SSID:   return s_c.ssid = (uint8_t)((s_c.ssid + 16 + by) & 15);
	case S_ICON:   return s_c.icon = (uint8_t)((s_c.icon + (int)APRS_ICONS + by) % (int)APRS_ICONS);
	case S_BEACON: return s_c.every = (uint8_t)((s_c.every + 4 + by) & 3);
	case S_REGION: {
		uint8_t r = region_of_freq();
		int idx = r == 0xFFu ? 0 : (int)r;

		if (by) {
			idx += by;
			if (idx < 0)
				idx += R_N;
			else if (idx >= R_N)
				idx -= R_N;
			s_freq = REGIONS[idx].freq;
		}
		return (uint8_t)idx;
	}
	default:
		if (by) {
			s_mode ^= 1u;
			FSKRX_Start(s_mode);
		}
		return s_mode;
	}
}

static bool typed_row(void) { return s_row == S_FREQ || s_row == S_CALL || s_row == S_LAT || s_row == S_LON; }

static void edit_start(void)
{
	s_view = V_EDIT;
	s_ed_n = 0;
	s_old_freq = s_freq;
	if (!typed_row())
		s_old = choice(0);
	else if (s_row == S_CALL) {
		for (; s_c.call[s_ed_n] && s_ed_n < 6u; s_ed_n++)
			s_ed[s_ed_n] = s_c.call[s_ed_n];
		s_ed[s_ed_n] = 0;
		TEXT_Start(&s_te, s_ed, 6, TEXT_CALL);   /* keypad letters, F numbers (ui/textentry.h) */
	} else
		s_ed_neg = (s_row == S_LAT ? s_c.lat : s_c.lon) < 0;
}

static void edit_done(void)
{
	if (s_row == S_FREQ) {
		uint32_t f = 0;

		if (s_ed_n) {
			for (unsigned k = 0; k < 6u; k++)
				f = f * 10u + (k < s_ed_n ? (uint32_t)(s_ed[k] - '0') : 0u);
			f *= 100u;                       /* kHz to 10 Hz */
			if (s_ed_n < 3u || f < 13000000u || f > 52000000u) {
				say("130 TO 520 MHZ");
				return;
			}
		}
		s_freq = f;                          /* none typed: the region's again */
	} else if (s_row == S_CALL) {
		char cs[7];
		uint8_t ss;
		s_ed[s_ed_n] = 0;
		if (!s_ed_n)
			s_c.call[0] = 0;
		else if (AX25_ParseCall(s_ed, cs, &ss))
			for (unsigned k = 0; k < 7u; k++)
				s_c.call[k] = cs[k];
		else {
			say("NOT A CALL SIGN");
			TEXT_Start(&s_te, s_ed, 6, TEXT_CALL);   /* go on typing */
			return;
		}
	} else {
		unsigned dd = s_row == S_LAT ? 2u : 3u;
		uint32_t deg = 0, min10 = 0;
		int32_t v;
		if (s_ed_n < dd + 3u) {
			say("TYPE ALL DIGITS");
			return;
		}
		for (unsigned k = 0; k < dd; k++)
			deg = deg * 10u + (uint32_t)(s_ed[k] - '0');
		for (unsigned k = dd; k < dd + 3u; k++)
			min10 = min10 * 10u + (uint32_t)(s_ed[k] - '0');
		if (min10 >= 600u || deg > (s_row == S_LAT ? 89u : 179u)) {
			say("OUT OF RANGE");
			return;
		}
		v = (int32_t)(deg * 6000u + min10 * 10u);
		if (s_ed_neg)
			v = -v;
		if (s_row == S_LAT)
			s_c.lat = v;
		else
			s_c.lon = v;
	}
	s_view = V_SET;
}

static void edit_key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (!typed_row()) {
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			(void)choice(k == KEY_ACT_UP ? 1 : -1);
		else if (k == KEY_ACT_MENU)
			s_view = V_SET;
		else if (k == KEY_ACT_EXIT) {        /* as it was */
			if (s_row == S_SSID)
				s_c.ssid = s_old;
			else if (s_row == S_ICON)
				s_c.icon = s_old;
			else if (s_row == S_BEACON)
				s_c.every = s_old;
			else if (s_row == S_REGION)
				s_freq = s_old_freq;
			else if (s_mode != s_old)
				(void)choice(1);
			s_view = V_SET;
		}
	} else if (s_row == S_CALL) {
		TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);
		s_ed_n = s_te.len;
		if (r == TEXT_DONE)
			edit_done();
		else if (r == TEXT_CANCEL)
			s_view = V_SET;
	} else if (k == KEY_ACT_EXIT) {
		s_view = V_SET;
	} else if (k == KEY_ACT_MENU) {
		edit_done();
	} else if (k == KEY_STAR) {
		if (s_row == S_FREQ)
			s_ed_n = 0;
		else
			s_ed_neg = !s_ed_neg;
	} else if (d >= 0) {
		unsigned dd = s_row == S_LAT ? 2u : 3u;
		if (s_ed_n < (s_row == S_FREQ ? 6u : dd + 3u))
			s_ed[s_ed_n++] = (char)('0' + d);
	}
	s_redraw = true;
}

/* ------------------------------------------------------------------ the cable monitor (debug builds) */
#if DEBUGGING
static char *ph(char *o, uint32_t v, unsigned d)
{
	for (unsigned k = d; k; k--) {
		unsigned x = v >> (4u * (k - 1u)) & 15u;
		*o++ = (char)(x < 10u ? '0' + x : 'A' + x - 10u);
	}
	*o = 0;
	return o;
}

static bool mword(const char **s, const char *w)
{
	const char *p = *s;
	while (*w)
		if (*p++ != *w++)
			return false;
	if (*p && *p != ' ')
		return false;
	while (*p == ' ')
		p++;
	*s = p;
	return true;
}

static uint32_t mhex(const char **s)
{
	uint32_t v = 0;
	const char *p = *s;
	for (;; p++) {
		char c = *p;
		if (c >= '0' && c <= '9') v = v << 4 | (uint32_t)(c - '0');
		else if (c >= 'A' && c <= 'F') v = v << 4 | (uint32_t)(c - 'A' + 10);
		else if (c >= 'a' && c <= 'f') v = v << 4 | (uint32_t)(c - 'a' + 10);
		else break;
	}
	while (*p == ' ')
		p++;
	*s = p;
	return v;
}

static bool mon(const char *a)
{
	char b[120], *o;
	const FskRxStat_t *st = FSKRX_Stat();

	if (mword(&a, "stat")) {
		o = put(b, "@syncs ");
		o = APPS_PutInt(o, st->syncs);
		o = put(o, " done ");
		o = APPS_PutInt(o, st->done);
		o = put(o, " words ");
		o = APPS_PutInt(o, st->words);
		o = put(o, " frames ");
		o = APPS_PutInt(o, st->frames);
		o = put(o, " bad ");
		o = APPS_PutInt(o, st->bad);
		o = put(o, " mode ");
		o = APPS_PutInt(o, st->mode);
		o = put(o, " order ");
		o = APPS_PutInt(o, st->order == 0xFF ? -1 : st->order);
		o = put(o, FSKRX_Inverted() ? " sync 0101" : " sync FEFE");
		MON_Line(b);
		o = put(b, "@regs");
		{
			static const uint8_t R[] = { 0x02, 0x0C, 0x3F, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x70, 0x72 };
			for (unsigned i = 0; i < sizeof R; i++) {
				*o++ = ' ';
				o = ph(o, R[i], 2);
				*o++ = '=';
				o = ph(o, BK4819_ReadRegister(R[i]), 4);
			}
		}
		MON_Line(b);
		return true;
	}
	if (mword(&a, "raw")) {
		uint16_t w[FSKRX_RAW];           /* not static: the debug build's module RAM is full */
		unsigned n = FSKRX_Raw(w);
		for (unsigned i = 0; i < n; ) {
			o = put(b, "@");
			for (unsigned k = 0; k < 16u && i < n; k++, i++) {
				o = ph(o, w[i], 4);
				*o++ = ' ';
			}
			*o = 0;
			MON_Line(b);
		}
		return true;
	}
	if (mword(&a, "mode")) {
		s_mode = (uint8_t)(mhex(&a) & 1u);
		FSKRX_Start(s_mode);
		s_redraw = true;
		return true;
	}
	if (mword(&a, "sync")) {             /* sync HHHH LLLL, or sync 0 0 = the flags, taking turns */
		uint16_t hi = (uint16_t)mhex(&a);
		FSKRX_SetSync(hi, (uint16_t)mhex(&a));
		return true;
	}
	if (mword(&a, "restart")) {
		FSKRX_Start(s_mode);
		return true;
	}
	if (mword(&a, "beacon")) {
		send_beacon();
		MON_Line(s_say);
		return true;
	}
	if (mword(&a, "conf")) {
		o = put(b, "@call ");
		o = APRS_CallText(o, &s_c);
		o = put(o, " lat ");
		o = APRS_LatText(o, s_c.lat);
		o = put(o, " lon ");
		o = APRS_LonText(o, s_c.lon);
		o = put(o, " icon ");
		o = put(o, APRS_IconName(s_c.icon));
		o = put(o, " every ");
		APPS_PutInt(o, s_c.every * 10);
		MON_Line(b);
		return true;
	}
	if (mword(&a, "heard")) {            /* heard <tnc2 text>: as if received (tests the list without a signal) */
		uint8_t f[AX25_MAX_FRAME];
		char src[10], dst[8], *p = src;
		const char *t = a, *info;
		unsigned n;
		while (*t && *t != '>' && p < src + 9)
			*p++ = *t++;
		*p = 0;
		if (*t++ != '>')
			return false;
		for (p = dst; *t && *t != ':' && *t != ',' && p < dst + 7; )
			*p++ = *t++;
		*p = 0;
		for (info = t; *info && *info != ':'; info++)
			;
		if (!*info)
			return false;
		info++;
		{
			unsigned il = 0;
			while (info[il])
				il++;
			n = AX25_BuildUi(f, sizeof f, dst, src, "", (const uint8_t *)info, il);
		}
		if (!n)
			return false;
		heard(f, n - 2u);
		return true;
	}
	MON_Line("@app: stat raw mode N sync HHHH LLLL restart beacon conf heard TNC2");
	return mword(&a, "help");
}
#endif

/* ------------------------------------------------------------------ the app */
static void enter(void)
{
	if (gAppMode) {                      /* as the main screen's mode */
		vm_start();
		return;
	}
	{
		const StorageFeature_t *st = store();
		uint32_t f = 0;

		s_freq = st && st->load(FREQ_KEY, &f, sizeof f) == sizeof f ? f : 0;
		s_freq_kept = s_freq;
	}
	s_vfo_was = gVfo;
	APP_HoldSaves(true);
	gVfo.freq = aprs_freq();
	gVfo.tx_freq = 0;
	gVfo.rx_only = false;
	gVfo.rx_tone = gVfo.tx_tone = 0;
	gVfo.narrow = false;
	gVfo.mod = MOD_FM;
	gVfo.ptt_id = 0;
	RADIO_Apply();
	start(true);
	gps_clear();
#if DEBUGGING
	gMonApp = mon;
#endif
	s_view = V_LIST;
	s_sel = 0;
	s_say_ms = 0;
	s_redraw = true;
	s_drawn = 0xFF;
}

static void leave(void)
{
	uint8_t p[APRS_PACK_LEN];

	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	gps_stop();
	FSKRX_Stop();
#if DEBUGGING
	gMonApp = 0;
#endif
	gVfo = s_vfo_was;
	RADIO_Apply();
	APP_HoldSaves(false);
	APRS_Pack(&s_c, p);
	APP_SetAprsConf(p);
	if (s_freq != s_freq_kept && store())
		(void)store()->save(FREQ_KEY, &s_freq, sizeof s_freq);
}

static AppsResult_t key(KEY_Code_t k)
{
	if (s_view == V_EDIT) {
		edit_key(k);
		return APPS_STAY;
	}
	if (s_view == V_TYPE) {
		type_key(k);
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_READ) {
		if (k == KEY_ACT_EXIT)
			s_view = V_MSG;
		else if (k == KEY_ACT_MENU) {
			reply_to(s_in[s_read].from);
			s_mrow = 1;
			type_start();
		} else if (k == KEY_ACT_UP && s_read)
			read_message((uint8_t)(s_read - 1u));
		else if (k == KEY_ACT_DOWN && s_read + 1u < s_in_n)
			read_message((uint8_t)(s_read + 1u));
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_MSG) {
		unsigned rows = 3u + s_in_n;
		if (k == KEY_ACT_EXIT)
			s_view = V_LIST;
		else if (k == KEY_ACT_UP)
			s_mrow = (uint8_t)((s_mrow + rows - 1u) % rows);
		else if (k == KEY_ACT_DOWN)
			s_mrow = (uint8_t)((s_mrow + 1u) % rows);
		else if (k == KEY_ACT_MENU) {
			if (s_mrow < 2u)
				type_start();
			else if (s_mrow == 2u)
				send_message();
			else
				read_message((uint8_t)(s_mrow - 3u));
		}
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_SET) {
		if (k == KEY_ACT_EXIT) {
			uint8_t p[APRS_PACK_LEN];
			APRS_Pack(&s_c, p);
			APRS_Unpack(p, &s_c);             /* as it will be kept (1/10 minute) */
			s_beacon_ms = every_ms();
			s_view = V_LIST;
			if (gVfo.freq != aprs_freq()) {
				gVfo.freq = aprs_freq();
				RADIO_Apply();
				FSKRX_Start(s_mode);
			}
		} else if (k == KEY_ACT_UP)
			s_row = (uint8_t)((s_row + S_N - 1u) % S_N);
		else if (k == KEY_ACT_DOWN)
			s_row = (uint8_t)((s_row + 1u) % S_N);
		else if (k == KEY_ACT_MENU)
			edit_start();
		s_redraw = true;
		return APPS_STAY;
	}
	if (s_view == V_DETAIL) {
		if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU)
			s_view = V_LIST;
		else if (k == KEY_2) {               /* a message to this station */
			reply_to(s_heard[s_sel].h.from);
			s_mrow = 1;
			s_view = V_MSG;
		}
		else if (k == KEY_ACT_UP && s_sel)
			s_sel--;
		else if (k == KEY_ACT_DOWN && s_sel + 1u < s_n)
			s_sel++;
		s_redraw = true;
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_UP && s_sel)
		s_sel--;
	else if (k == KEY_ACT_DOWN && s_sel + 1u < s_n)
		s_sel++;
	else if (k == KEY_ACT_MENU && s_n)
		s_view = V_DETAIL;
	else if (k == KEY_STAR) {
		s_view = V_SET;
		s_row = 0;
	} else if (k == KEY_2) {
		s_view = V_MSG;
		s_mrow = unread() ? 3u : s_to[0] ? 1u : 0u;
	} else if (k == KEY_1)
		send_beacon();
	else if (k == KEY_0) {
		s_mode ^= 1u;
		FSKRX_Start(s_mode);
		say(s_mode ? "RX 1200/2400" : "RX 1200/2200");
	}
	s_redraw = true;
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	const uint8_t *f;
	unsigned n;

	gps_poll();
	n = FSKRX_Poll(&f);
	if (n)
		heard(f, n);
#if DEBUGGING
	{
		static uint16_t syn;
		if (FSKRX_Stat()->syncs != syn) {
			char b[12];
			syn = FSKRX_Stat()->syncs;
			APPS_PutInt(b, syn);
			MON_Event("fsk sync", b);
		}
	}
#endif
	if (s_say_ms && (s_say_ms = s_say_ms > APP_TICK_MS ? (uint16_t)(s_say_ms - APP_TICK_MS) : 0) == 0)
		s_redraw = true;
	if ((s_stat_ms = (uint16_t)(s_stat_ms + APP_TICK_MS)) >= 1000u) {   /* counts and ages */
		s_stat_ms = 0;
		if (s_view == V_LIST)
			s_redraw = true;
	}
	timers(s_view == V_LIST);
	if (full || s_redraw || s_drawn != s_view) {
		draw(full || (s_drawn != s_view && s_view <= V_DETAIL) || (s_drawn >= V_SET) != (s_view >= V_SET) || (s_drawn >= V_MSG) != (s_view >= V_MSG));   /* the title */
		s_drawn = s_view;
		s_redraw = false;
	}
	return APPS_STAY;
}

USER_APP_FULL("APRS", enter, key, tick, leave, false, false,
	"UP/DN  PICK\nMENU  DETAILS\n1  SEND BEACON\n2  MESSAGES\n*  SETTINGS\n0  RX MODE\nEXIT  LEAVE\nIN SETTINGS:\nMENU  PICK OR KEEP\nUP/DN  CHANGE\n*  N/S OR E/W", 0);
