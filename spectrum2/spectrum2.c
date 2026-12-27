/* Open-UV5R-Mini: ENH SPECTRUM, after the UV-K5 spectrum (fagci's, as in F4HWN's firmware).
 *
 * The same app as on the UV-K5: a sweep of 16, 32, 64 or 128 frequencies one scan step apart, centred on (or
 * starting at) the VFO's frequency, each measured with RADIO_ProbeRssi and drawn as a bar; 128 pixels wide, so a
 * 128-step sweep is one pixel a bar. The scale is the UV-K5's: the bottom follows the quietest column of the sweep
 * (dbMin, so the noise shows as a low uneven line) and the top is dbMax, moved with 3 and 9. The UV-K5's trigger
 * level is the squelch here: a dashed line on the graph, the level at which the sweep stops and listens. The sweep
 * always runs its whole pass, and when the strongest column of the pass is at or above it the sweep parks there,
 * plays it (RADIO_ProbeListen) and goes on when it has been quiet for a second. The strongest column is kept as the
 * peak, marked with an arrow over the graph and its frequency and level under it.
 *
 * Keys, the UV-K5's wherever this radio has the key: UP/DOWN move the band by the move step; 1 / 7 the scan step
 * (0.01 kHz to 100 kHz, a round through the UV-K5's 15 values); 2 / 8 the move step; 3 / 9 the top of the scale
 * (dbMax); 4 the columns (128, 64, 32, 16); 5 tune by number (* is the decimal point, EXIT rubs digits out, MENU
 * takes it); 0 the modulation and 6 the listening filter (wide / narrow); F+UP the squelch up and * / F+DOWN down;
 * = the still screen (the level there as a meter, UP/DOWN tuning it, A/B monitor), = again the info page, its
 * squelch line pinned over nine scrollable lines of keys and settings; A/B skips the peak column; MENU tunes the VFO
 * to the peak and goes back (the UV-K5 does that with PTT, which here belongs to the system); EXIT goes back. The
 * digits are the UV-K5's keys, so the muscle memory carries over.
 *
 * The F key (KEY_HASH here) is the squelch up. A tap of F alone cannot reach an app on this radio: the firmware
 * takes it to arm F, and passes an app only F together with the next key. F+UP arrives as KEY_HASH and F+DOWN as
 * KEY_STAR, which is also what * sends, so F+UP raises the squelch and F+DOWN and * lower it.
 *
 * Not here, because this radio's app interface has no way to it: the UV-K5's backlight key (the flashlight key is
 * the system's), and the still screen's LNAs / LNA / PGA / IF register menu (the chip's gain belongs to the
 * firmware's AGC, and an app writing it would fight the AM fix). The modulation key is here: it is the radio's own
 * modulation (gVfo.mod), so it stays as it was left, as it does on the UV-K5.
 *
 * The scale's dBm is raw / 2 - 160, the same as RADIO_Rssi; the UV-K5's band correction table is not here. */
#include "app/userapp.h"
#include "driver/bk4819.h"

#define SETTLE_US    3200u               /* F4HWN's scan delay, as RADIO_ProbeRssi wants it */
#define PER_TICK     3u                  /* columns a tick: about 10 ms of waiting */
#define LISTEN_TICKS 100u                /* the UV-K5's listenT = 1000 ms */

#define BAND_Y       12u                 /* the ruler and the peak arrow */
#define GRAPH_Y      15u
#define GRAPH_H      78u
#define GRAPH_BOT    (GRAPH_Y + GRAPH_H) /* the row under a full bar */
#define LINE1_Y      96u
#define LINE2_Y      107u
#define LINE3_Y      118u

#define MSS_NONE     0xFFFFu             /* a column skipped (A/B on the peak) */
#define INFO_N       36u                 /* the info page's lines */
#define INFO_ROWS    9u                  /* the scrollable ones; line 0 (the squelch) stays */
#define INFO_MAX     (INFO_N - 1u - INFO_ROWS)   /* the last s_top */

typedef enum { SP_SPECTRUM, SP_INPUT, SP_STILL, SP_INFO } SpState_t;

/* the UV-K5's scan steps, in 10 Hz: 0.01 kHz to 100 kHz */
static const uint16_t STEP[] = { 1, 10, 50, 100, 250, 500, 625, 833, 1000, 1250, 1500, 2000, 2500, 5000, 10000 };
#define STEP_N ((uint8_t)(sizeof STEP / sizeof STEP[0]))

static uint32_t s_cur;                   /* the sweep's currentFreq: the centre with narrow steps, the left edge with wide ones */
static uint32_t s_peak_f, s_listen_f, s_still_f;
static uint16_t s_rssi[128];             /* raw, dBm = raw / 2 - 160; MSS_NONE = skipped */
static uint16_t s_squelch;               /* raw: the UV-K5's trigger level, the squelch here */
static uint16_t s_peak_rssi, s_max_rssi, s_min_rssi;
static uint32_t s_fstep;                 /* the move step, 10 Hz */
static uint8_t  s_steps, s_step;         /* columns (0 = 128) and the scan step's place in STEP */
static uint8_t  s_at, s_peak_i, s_max_i, s_peak_age, s_listen_wait, s_top;   /* s_top: the info page's first line */
static uint8_t  s_state, s_prev;
static uint8_t  s_typed, s_dot;
static int16_t  s_db_min, s_db_max;
static bool     s_swept, s_listening, s_monitor, s_narrow, s_bad, s_still_open;
static KEY_Code_t s_digits[10];
static uint16_t s_still_raw;

static uint8_t  cols(void)   { return (uint8_t)(128u >> s_steps); }
static uint8_t  col_w(void)  { return (uint8_t)(1u << s_steps); }
static uint16_t step_hz(void) { return STEP[s_step]; }
static uint32_t span(void)   { return (uint32_t)step_hz() * cols(); }
/* the UV-K5 is centred on the VFO below 2.5 kHz steps, and starts at it from there up */
static bool     centred(void) { return s_step < 4u; }
static uint32_t f_start(void) { return centred() ? s_cur - span() / 2u : s_cur; }
static uint32_t f_at(uint8_t i) { return f_start() + (uint32_t)i * step_hz(); }

static int      dbm_of(uint16_t raw) { return (int)(raw / 2u) - 160; }
static uint16_t raw_of(int dbm) { return (uint16_t)((dbm + 160) * 2); }

/* "SQUELCH -85": the one place the level is named and written */
static char *put_squelch(char *b)
{
	b = Put(b, "SQUELCH ");
	return PutInt(b, dbm_of(s_squelch));
}

static const char *mod_name(void)
{
	return gVfo.mod == MOD_AM ? "AM" : gVfo.mod == MOD_USB ? "USB" : gVfo.mod == MOD_FM ? "FM" : "AUTO";
}

static void clamp_cur(void)
{
	uint32_t half = centred() ? span() / 2u : 0u, start;

	if (s_cur < FREQ_MIN + half)
		s_cur = FREQ_MIN + half;
	start = f_start();
	if (start + span() > FREQ_MAX)
		s_cur = FREQ_MAX - span() + half;
}

static uint8_t height(uint16_t raw)
{
	int lo = raw_of(s_db_min), hi = raw_of(s_db_max), v = (int)raw;

	if (hi <= lo)
		hi = lo + 1;
	if (v <= lo)
		return 0;
	if (v >= hi)
		return GRAPH_H;
	return (uint8_t)(((v - lo) * (int)GRAPH_H + (hi - lo) / 2) / (hi - lo));
}

static void clamp_squelch(void)
{
	int lo = raw_of(s_db_min), hi = raw_of(s_db_max);

	if ((int)s_squelch < lo)
		s_squelch = (uint16_t)lo;
	if ((int)s_squelch > hi)
		s_squelch = (uint16_t)hi;
}

static void squelch_up(void)
{
	s_squelch = (uint16_t)(s_squelch + 2u);
	clamp_squelch();
}

static void squelch_down(void)
{
	s_squelch = s_squelch > 2u ? (uint16_t)(s_squelch - 2u) : 0;
	clamp_squelch();
}

/* ------------------------------------------------------------------------------------------- text */

static char *put_freq(char *b, uint32_t f)        /* "145.52000" */
{
	uint32_t r = f % 100000u;

	b = PutInt(b, (int)(f / 100000u));
	*b++ = '.';
	for (uint32_t d = 10000u; d; d /= 10u)
		*b++ = (char)('0' + r / d % 10u);
	*b = 0;
	return b;
}

static char *put_step(char *b)                    /* "25.00K", "8.33K", "0.01K", "100K" */
{
	uint16_t s = step_hz();

	b = PutInt(b, (int)(s / 100u));
	if (s % 100u) {
		*b++ = '.';
		*b++ = (char)('0' + s / 10u % 10u);
		if (s % 10u)
			*b++ = (char)('0' + s % 10u);
	}
	*b++ = 'K';
	*b = 0;
	return b;
}

/* ------------------------------------------------------------------------------------------- the graph */

static void arrow(void)
{
	uint8_t x = (uint8_t)(s_peak_i * col_w());

	for (int d = -2; d <= 2; d++) {
		int px = (int)x + d;

		if (px < 0 || px > 127)
			continue;
		ST7735S_FillRect((uint8_t)px, (uint8_t)BAND_Y, 1, (uint8_t)(3 - (d < 0 ? -d : d)), COLOR_WARN);
	}
}

/* the ruler above the graph: 100 kHz, 500 kHz and 1 MHz marks, the centre, the peak's arrow */
static void ticks(void)
{
	uint16_t st = step_hz();

	ST7735S_FillRect(0, (uint8_t)BAND_Y, LCD_WIDTH, 3, COLOR_BG);
	for (uint8_t i = 0; i < cols(); i++) {
		uint32_t f = f_at(i);
		uint8_t h = f % 100000u < st ? 3u : f % 50000u < st ? 2u : f % 10000u < st ? 1u : 0u;
		uint8_t x = (uint8_t)(i * col_w() + (col_w() >> 1));

		if (h)
			ST7735S_FillRect(x, (uint8_t)(GRAPH_Y - h), 1, h, COLOR_DIM);
	}
	if (centred())
		ST7735S_FillRect(63, (uint8_t)BAND_Y, 2, 3, COLOR_ACCENT);
	if (s_peak_rssi)
		arrow();
}

static void bar(uint8_t i)
{
	uint8_t w = col_w(), x = (uint8_t)(i * w);
	uint16_t raw = s_rssi[i];
	uint8_t h = raw == MSS_NONE ? 0u : height(raw);
	uint8_t dash = height(s_squelch);

	ST7735S_FillRect(x, (uint8_t)GRAPH_Y, w, GRAPH_H, COLOR_BG);
	if (h)
		ST7735S_FillRect(x, (uint8_t)(GRAPH_BOT - h), w, h,
		                 s_peak_rssi && i == s_peak_i ? COLOR_WARN : COLOR_RX);
	if (raw != MSS_NONE && i % 2u == 0 && h < dash)     /* the squelch level, dashed */
		ST7735S_FillRect((uint8_t)(x + (w >> 1)), (uint8_t)(GRAPH_BOT - dash), 1, 1, COLOR_DIM);
}

static void bars(void)
{
	for (uint8_t i = 0; i < cols(); i++)
		bar(i);
}

static void labels(void)
{
	char b[26], *o = b;

	o = PutInt(o, cols());
	o = Put(o, "X ");
	put_step(o);
	UI_TitleRight(b, COLOR_DIM);

	o = b;
	if (centred()) {                     /* as the UV-K5: the centre and the move step */
		o = put_freq(o, s_cur);
		o = Put(o, " +-");
		o = PutInt(o, (int)(s_fstep / 100u));
		o = Put(o, "K");
	} else {                             /* the band, its two ends */
		o = put_freq(o, f_start());
		o = Put(o, " ");
		o = put_freq(o, f_start() + span());
	}
	UI_PrintPadded(b, 2, LINE1_Y, COLOR_DIM, COLOR_BG, 21);
}

static void status(void)
{
	char b[26], *o = b;

	if (s_listening) {                   /* listening on a signal */
		o = Put(o, "RX ");
		o = put_freq(o, s_listen_f);
		o = Put(o, " ");
		o = PutInt(o, dbm_of(s_peak_rssi));
		o = Put(o, "DBM");
	} else if (s_peak_rssi) {
		o = Put(o, "PK ");
		o = put_freq(o, s_peak_f);
		o = Put(o, " ");
		o = PutInt(o, dbm_of(s_peak_rssi));
		o = Put(o, "DBM");
	} else
		o = Put(o, s_swept ? "NO SIGNAL" : "SWEEPING");
	UI_PrintPadded(b, 2, LINE2_Y, s_listening ? COLOR_RX : s_peak_rssi ? COLOR_INFO : COLOR_DIM, COLOR_BG, 21);

	o = put_squelch(b);
	o = Put(o, "  ");
	o = Put(o, mod_name());
	o = Put(o, s_narrow ? " N" : " W");
	UI_PrintPadded(b, 2, LINE3_Y, COLOR_DIM, COLOR_BG, 21);
}

static void frame(void)
{
	Clear("SPECTRUM", "");
	labels();
	ticks();
	bars();
	status();
}

/* the chip's listening filter: the firmware's two, wide and narrow (REG_43) */
static void listen_filter(void)
{
	BK4819_WriteRegister(BK4819_REG_43, (s_narrow || gVfo.mod == MOD_AM) ? 0x4048 : 0x3028);
}

/* ------------------------------------------------------------------------------------------- the sweep */

static void relaunch(void)
{
	for (unsigned i = 0; i < sizeof s_rssi / sizeof s_rssi[0]; i++)
		s_rssi[i] = 0;
	s_at = 0;
	s_swept = false;
	s_max_rssi = 0;
	s_min_rssi = 0xFFFFu;
	s_max_i = 0;
	s_peak_rssi = 0;
	s_peak_f = 0;
	s_peak_age = 0;
	s_listening = false;
	s_listen_wait = 0;
	RADIO_ProbeListen(0);
	BK4819_WriteRegister(BK4819_REG_43, 0x3028);   /* the sweep's own filter */
	gAppsTune = s_cur;
	frame();
}

static void resume(void)                 /* after listening: the sweep again, the picture kept */
{
	s_at = 0;
	s_swept = false;
	s_max_rssi = 0;
	s_min_rssi = 0xFFFFu;
	s_max_i = 0;
	BK4819_WriteRegister(BK4819_REG_43, 0x3028);
	status();
}

static void measure(uint8_t i)
{
	uint32_t f = f_at(i);
	uint16_t r;

	if (s_rssi[i] == MSS_NONE)           /* skipped with A/B */
		return;
	r = f >= FREQ_MIN && f <= FREQ_MAX ? RADIO_ProbeRssi(f, SETTLE_US) : 0;
	s_rssi[i] = r;
	if (r) {
		if (r > s_max_rssi) {
			s_max_rssi = r;
			s_max_i = i;
		}
		if (r < s_min_rssi)
			s_min_rssi = r;
	}
	bar(i);
}

static void sweep_done(void)
{
	s_swept = true;
	if (s_min_rssi != 0xFFFFu && s_min_rssi != 0) {   /* dbMin follows the noise, as the UV-K5 */
		int db = dbm_of(s_min_rssi);

		if (db != s_db_min) {
			s_db_min = (int16_t)db;
			if (s_db_max < s_db_min + 12)
				s_db_max = (int16_t)(s_db_min + 12);
			clamp_squelch();
		}
	}
	/* The peak: the strongest column, kept while nothing beats it and for 8 sweeps (the UV-K5's peak.t, 1024
	 * steps, a little over 8 sweeps of 128). A sweep with no signal clears it, so it can't listen on a dead one. */
	s_peak_age++;
	if (s_peak_age >= 8u || !s_peak_rssi || (s_max_rssi && s_max_rssi >= s_peak_rssi)) {
		uint8_t old = s_peak_i;

		if (s_max_rssi) {
			s_peak_i = s_max_i;
			s_peak_f = f_at(s_max_i);
			s_peak_rssi = s_max_rssi;
		} else {
			s_peak_f = 0;
			s_peak_rssi = 0;
		}
		s_peak_age = 0;
		gAppsTune = s_peak_f ? s_peak_f : s_cur;
		if (old != s_peak_i || !s_peak_rssi)
			bar(old);
	}
	s_max_rssi = 0;
	s_min_rssi = 0xFFFFu;
	s_max_i = 0;
	s_at = 0;
	bars();
	ticks();
	labels();
	status();
	if (s_peak_rssi >= s_squelch) {      /* over the level: stop and listen, as the UV-K5 */
		s_listening = true;
		s_listen_f = s_peak_f;
		s_listen_wait = LISTEN_TICKS;
		RADIO_ProbeListen(s_listen_f);
		listen_filter();
		status();
	}
}

static void sweep_tick(void)
{
	if (s_listening) {
		uint16_t r;

		if (s_listen_wait) {
			s_listen_wait--;
			return;
		}
		r = RADIO_ProbeLevel();
		if (r) {
			s_peak_rssi = r;
			s_rssi[s_peak_i] = r;
			bar(s_peak_i);
			status();
		}
		if (r && r >= s_squelch) {       /* still there: another second */
			s_listen_wait = LISTEN_TICKS;
			return;
		}
		RADIO_ProbeListen(0);            /* gone: the sweep again */
		s_listening = false;
		resume();
		return;
	}
	for (unsigned n = 0; n < PER_TICK; n++) {
		measure(s_at);
		if (++s_at >= cols()) {
			sweep_done();
			return;
		}
	}
}

/* ------------------------------------------------------------------------------------------- still */

static uint8_t meter_x(int dbm)
{
	if (dbm < -130)
		dbm = -130;
	if (dbm > -40)
		dbm = -40;
	return (uint8_t)(4 + (dbm + 130) * 120 / 90);
}

static uint8_t sunits(int dbm)
{
	static const uint8_t MAP[] = { 121, 115, 109, 103, 97, 91, 85, 79, 73, 63 };

	dbm = -dbm;
	for (uint8_t i = 0; i < (uint8_t)sizeof MAP; i++)
		if (dbm >= MAP[i])
			return i;
	return 10;
}

static void still_values(void)
{
	char b[24], *o = b;
	int dbm = dbm_of(s_still_raw);
	uint8_t x = meter_x(dbm), tx = meter_x(dbm_of(s_squelch));

	o = Put(o, "S");
	o = PutInt(o, sunits(dbm));
	UI_PrintString(b, 4, 56, COLOR_INFO, COLOR_BG, 2);

	o = b;
	o = PutInt(o, dbm);
	ST7735S_FillRect(42, 54, 52, 18, COLOR_BG);
	UI_PrintString(b, 42, 56, COLOR_TEXT, COLOR_BG, 2);
	UI_PrintString("DBM", 96, 62, COLOR_DIM, COLOR_BG, 1);

	ST7735S_FillRect(4, 44, 120, 12, COLOR_BG);         /* the meter, its squelch mark and all */
	ST7735S_FillRect(4, 46, 120, 8, COLOR_FAINT);
	if (x > 4)
		ST7735S_FillRect(4, 46, (uint8_t)(x - 4), 8, dbm >= -93 ? COLOR_WARN : COLOR_RX);
	if (!s_monitor)                                     /* as the UV-K5: no mark while monitoring */
		ST7735S_FillRect(tx > 5 ? (uint8_t)(tx - 1) : 4, 44, 2, 12, COLOR_TX);

	o = b;
	o = put_squelch(b);
	o = Put(o, s_monitor ? " MON" : "");
	UI_PrintPadded(b, 2, 78, COLOR_DIM, COLOR_BG, 21);

	o = b;
	o = Put(o, "0 ");
	o = Put(o, mod_name());
	o = Put(o, " 6 ");
	o = Put(o, s_narrow ? "N " : "W ");
	o = PutInt(o, s_db_min);
	o = Put(o, "/");
	o = PutInt(o, s_db_max);
	UI_PrintPadded(b, 2, 90, COLOR_DIM, COLOR_BG, 21);
}

static void still_frame(void)
{
	char b[12];

	ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
	UI_TitleBar("SPECTRUM", "STILL");
	put_freq(b, s_still_f);
	UI_PrintString(b, 4, 14, COLOR_TEXT, COLOR_BG, 2);
	UI_PrintString("MENU VFO =INFO EXIT", 2, 118, COLOR_DIM, COLOR_BG, 1);
	still_values();
}

static void still_show(void)            /* back to the meter, its frequency kept */
{
	s_state = SP_STILL;
	s_still_raw = 0;
	s_still_open = false;
	RADIO_ProbeListen(0);
	still_frame();
}

static void still_enter(void)
{
	s_still_f = s_peak_f ? s_peak_f : (centred() ? s_cur : s_cur + span() / 2u);
	s_listening = false;
	still_show();
}

static void still_tick(void)
{
	uint16_t r;

	if (s_still_open) {
		r = RADIO_ProbeLevel();
		if (r && (s_monitor || r >= s_squelch)) {
			if (r != s_still_raw) {
				s_still_raw = r;
				still_values();
			}
			return;
		}
		RADIO_ProbeListen(0);
		s_still_open = false;
	}
	r = RADIO_ProbeRssi(s_still_f, SETTLE_US);
	if (r != s_still_raw) {
		s_still_raw = r;
		still_values();
	}
	if (r && (s_monitor || r >= s_squelch)) {
		RADIO_ProbeListen(s_still_f);
		listen_filter();
		s_still_open = true;
	}
}

/* ------------------------------------------------------------------------------------------- info page */

/* The keys and the settings a line at a time. Ten rows on the screen, UP/DOWN to scroll, a bar at the right for
 * where in the list it is; a line starting with \1 is a section's title. */
static void info_line(uint8_t i, char *b)
{
	char *o = b;

	b[0] = 0;
	switch (i) {
	case 0:
		o = Put(o, "\1");
		o = put_squelch(o);
		o = Put(o, " DBM");
		break;
	case 1: o = Put(o, "* F+DN DOWN F+UP UP"); break;
	case 2: o = Put(o, "THE SWEEP STOPS AND"); break;
	case 3: o = Put(o, "LISTENS IF A COLUMN"); break;
	case 4: o = Put(o, "IS OVER THE LEVEL"); break;
	case 6: o = Put(o, "\1SWEEP"); break;
	case 7: o = Put(o, "SCAN STEP "); put_step(o); break;
	case 8: o = Put(o, "MOVE STEP "); o = PutInt(o, (int)(s_fstep / 100u)); o = Put(o, "K"); break;
	case 9:
		o = Put(o, "SCALE ");
		o = PutInt(o, s_db_min);
		o = Put(o, "..");
		o = PutInt(o, s_db_max);
		o = Put(o, " DBM");
		break;
	case 10: o = Put(o, "COLUMNS "); o = PutInt(o, cols()); break;
	case 11: o = Put(o, "MOD "); o = Put(o, mod_name()); break;
	case 12: o = Put(o, "FILTER "); o = Put(o, s_narrow ? "NARROW" : "WIDE"); break;
	case 14: o = Put(o, "\1KEYS"); break;
	case 15: o = Put(o, "UP/DN  MOVE BAND"); break;
	case 16: o = Put(o, "1 / 7  SCAN STEP"); break;
	case 17: o = Put(o, "2 / 8  MOVE STEP"); break;
	case 18: o = Put(o, "3 / 9  SCALE TOP"); break;
	case 19: o = Put(o, "4      COLUMNS"); break;
	case 20: o = Put(o, "5      TUNE BY NO"); break;
	case 21: o = Put(o, "0      MODULATION"); break;
	case 22: o = Put(o, "6      LISTEN FILTER"); break;
	case 23: o = Put(o, "*      SQUELCH DOWN"); break;
	case 24: o = Put(o, "F+UP   SQUELCH UP"); break;
	case 25: o = Put(o, "A/B    SKIP PEAK"); break;
	case 26: o = Put(o, "=      STILL METER"); break;
	case 27: o = Put(o, "= AGAIN INFO HERE"); break;
	case 28: o = Put(o, "MENU   TUNE TO PEAK"); break;
	case 29: o = Put(o, "EXIT   LEAVE"); break;
	case 31: o = Put(o, "\1STILL"); break;
	case 32: o = Put(o, "UP/DN  TUNE METER"); break;
	case 33: o = Put(o, "A/B    MONITOR"); break;
	case 34: o = Put(o, "MENU   VFO TO IT"); break;
	case 35: o = Put(o, "5      TUNE BY NO"); break;
	default: break;
	}
}

static void info_row(uint8_t i, uint8_t y)
{
	char b[24];
	const char *t = b;
	uint16_t c = COLOR_TEXT;

	b[0] = 0;
	if (i < INFO_N)
		info_line(i, b);
	if (!*t)
		return;
	if (*t == '\1') {
		t++;
		c = COLOR_INFO;
	}
	UI_PrintPadded(t, 2, y, c, COLOR_BG, 20);
}

static void info_frame(void)
{
	uint8_t bar = (uint8_t)(INFO_ROWS * 90u / (INFO_N - 1u));

	ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
	UI_TitleBar("SPECTRUM", "INFO");
	info_row(0, 14);                       /* the squelch: always in sight */
	for (uint8_t r = 0; r < INFO_ROWS; r++)
		info_row((uint8_t)(1u + s_top + r), (uint8_t)(24u + 10u * r));
	ST7735S_FillRect(125, 24, 2, 90, COLOR_FAINT);
	ST7735S_FillRect(125, (uint8_t)(24u + s_top * (90u - bar) / INFO_MAX), 2, bar, COLOR_ACCENT);
	UI_PrintString("UP/DN SCROLL  =SWEEP", 2, 118, COLOR_DIM, COLOR_BG, 1);
}

static void info_enter(void)
{
	s_state = SP_INFO;
	s_top = 0;
	s_listening = false;
	s_still_open = false;
	RADIO_ProbeListen(0);
	info_frame();
}

static AppsResult_t info_key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) {
		still_show();
		return APPS_STAY;
	}
	if (k == KEY_EQUALS) {               /* the cycle: sweep, still, info, sweep */
		s_state = SP_SPECTRUM;
		relaunch();
		return APPS_STAY;
	}
	if (k == KEY_ACT_UP) {
		if (!s_top)
			return APPS_STAY;
		s_top--;
	} else if (k == KEY_ACT_DOWN) {
		if (s_top >= INFO_MAX)
			return APPS_STAY;
		s_top++;
	} else if (k == KEY_STAR) {
		squelch_down();
	} else if (k == KEY_HASH) {
		squelch_up();
	} else
		return APPS_STAY;
	info_frame();
	return APPS_STAY;
}

/* ------------------------------------------------------------------------------------------- frequency input */

static uint32_t input_value(void)
{
	uint8_t dot = s_dot ? s_dot : s_typed;
	uint32_t base = 100000u, f = 0;

	for (int i = (int)dot - 1; i >= 0; i--) {
		f += (uint32_t)(s_digits[i] - KEY_0) * base;
		base *= 10u;
	}
	base = 10000u;
	for (int i = (int)dot + 1; i < (int)s_typed; i++) {
		f += (uint32_t)(s_digits[i] - KEY_0) * base;
		base /= 10u;
	}
	return f;
}

static void input_text(char *b)          /* "145.520---" */
{
	for (int i = 0; i < 10; i++)
		b[i] = i < s_typed ? (s_digits[i] <= KEY_9 ? (char)('0' + s_digits[i] - KEY_0) : '.') : '-';
	b[10] = 0;
}

static void input_frame(void)
{
	char b[12];

	ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
	UI_TitleBar("SPECTRUM", "TUNE");
	input_text(b);
	UI_PrintString(b, 4, 34, COLOR_WARN, COLOR_BG, 2);
	UI_PrintString("0-9 TYPE  * DOT", 2, 92, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString("EXIT BACKSPACE", 2, 103, COLOR_DIM, COLOR_BG, 1);
	UI_PrintString(s_bad ? "NOT RECEIVED" : "MENU  TAKE IT", 2, 118, s_bad ? COLOR_TX : COLOR_INFO, COLOR_BG, 1);
}

static void input_enter(void)
{
	s_prev = s_state;
	s_state = SP_INPUT;
	s_typed = 0;
	s_dot = 0;
	s_bad = false;
	s_listening = false;                 /* no probe audio over the typing */
	s_still_open = false;
	RADIO_ProbeListen(0);
	input_frame();
}

static AppsResult_t input_key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_bad = false;
	if (k == KEY_ACT_MENU) {
		uint32_t f = input_value();

		if (!FREQ_OK(f)) {               /* as the UV-K5: not a frequency the receiver has */
			s_bad = true;
			input_frame();
			return APPS_STAY;
		}
		if (s_prev == SP_STILL) {
			s_still_f = f;
			s_still_raw = 0;
			s_still_open = false;
			RADIO_ProbeListen(0);
			s_state = SP_STILL;
			still_frame();
		} else {
			s_cur = f;
			clamp_cur();
			s_state = SP_SPECTRUM;
			relaunch();
		}
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT) {
		if (!s_typed) {
			s_state = s_prev;
			if (s_state == SP_STILL)
				still_frame();
			else
				relaunch();
			return APPS_STAY;
		}
		s_typed--;
		if (s_dot == s_typed)
			s_dot = 0;
		input_frame();
		return APPS_STAY;
	}
	if (d >= 0 || k == KEY_STAR) {
		if (k == KEY_STAR && (s_typed == 0 || s_dot))
			return APPS_STAY;
		if (s_typed >= 10)
			return APPS_STAY;
		if (k == KEY_STAR)
			s_dot = s_typed;
		s_digits[s_typed++] = k;
		input_frame();
	}
	return APPS_STAY;
}

/* ------------------------------------------------------------------------------------------- keys */

static void next_mod(void)
{
	uint8_t sq = gVfo.squelch;

	if (s_listening) {
		RADIO_ProbeListen(0);
		s_listening = false;
	}
	s_still_open = false;
	gVfo.mod = gVfo.mod == MOD_FM ? MOD_AM : gVfo.mod == MOD_AM ? MOD_USB : MOD_FM;
	if (!sq)
		gVfo.squelch = 1;                /* squelch 0: APPLY would open the audio over the sweep */
	RADIO_Apply();                       /* the chip's demodulator, and the filter AM needs */
	gVfo.squelch = sq;
}

static uint16_t tune_step(void)          /* the UV-K5's modulationTypeTuneSteps */
{
	return gVfo.mod == MOD_AM ? 50u : gVfo.mod == MOD_USB ? 10u : 100u;
}

static AppsResult_t still_key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) {
		s_still_open = false;
		RADIO_ProbeListen(0);
		s_state = SP_SPECTRUM;
		relaunch();
		return APPS_STAY;
	}
	if (k == KEY_ACT_MENU) {
		gAppsTune = s_still_f;
		return APPS_TUNE;
	}
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		uint32_t f = s_still_f;

		if (k == KEY_ACT_UP && f < FREQ_MAX)
			f += tune_step();
		else if (k == KEY_ACT_DOWN && f > FREQ_MIN)
			f -= tune_step();
		s_still_f = f;
		s_still_raw = 0;
		s_still_open = false;
		RADIO_ProbeListen(0);
		still_frame();
		return APPS_STAY;
	}
	if (k == KEY_EQUALS) {
		info_enter();
		return APPS_STAY;
	}
	if (k == KEY_STAR)
		squelch_down();
	else if (k == KEY_HASH)
		squelch_up();
	else if (k == KEY_0)
		next_mod();
	else if (k == KEY_3) {
		if (s_db_max < 10)
			s_db_max++;
	} else if (k == KEY_9) {
		if (s_db_max > 12 + s_db_min)
			s_db_max--;
	} else if (k == KEY_6)
		s_narrow = !s_narrow;
	else if (k == KEY_AB) {
		s_monitor = !s_monitor;
		s_still_open = false;
		RADIO_ProbeListen(0);
	} else if (k == KEY_5) {
		input_enter();
		return APPS_STAY;
	} else
		return APPS_STAY;
	clamp_squelch();
	s_still_raw = 0;
	s_still_open = false;
	RADIO_ProbeListen(0);
	still_values();
	return APPS_STAY;
}

static AppsResult_t spectrum_key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_MENU) {
		if (!s_peak_rssi)
			return APPS_STAY;
		gAppsTune = s_peak_f;
		return APPS_TUNE;
	}
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (k == KEY_ACT_UP && s_cur + s_fstep <= FREQ_MAX)
			s_cur += s_fstep;
		else if (k == KEY_ACT_DOWN && s_cur >= FREQ_MIN + s_fstep)
			s_cur -= s_fstep;
		else
			return APPS_STAY;
	} else if (k == KEY_1)
		s_step = s_step == STEP_N - 1u ? 0 : (uint8_t)(s_step + 1u);
	else if (k == KEY_7)
		s_step = s_step == 0 ? (uint8_t)(STEP_N - 1u) : (uint8_t)(s_step - 1u);
	else if (k == KEY_2 || k == KEY_8) {
		uint16_t diff = (uint16_t)(step_hz() * 4u);

		if (k == KEY_2 && s_fstep < 200000u)
			s_fstep += diff;
		else if (k == KEY_8 && s_fstep > 10000u)
			s_fstep -= diff;
		else
			return APPS_STAY;
	} else if (k == KEY_3) {
		if (s_db_max < 10)
			s_db_max++;
	} else if (k == KEY_9) {
		if (s_db_max > 12 + s_db_min)
			s_db_max--;
	} else if (k == KEY_4)
		s_steps = s_steps == 0 ? 3 : (uint8_t)(s_steps - 1u);
	else if (k == KEY_5) {
		input_enter();
		return APPS_STAY;
	} else if (k == KEY_0)
		next_mod();
	else if (k == KEY_6)
		s_narrow = !s_narrow;
	else if (k == KEY_STAR)
		squelch_down();
	else if (k == KEY_HASH)
		squelch_up();
	else if (k == KEY_EQUALS) {
		still_enter();
		return APPS_STAY;
	} else if (k == KEY_AB) {            /* as the UV-K5's SIDE1: the peak column, not measured again */
		if (!s_peak_rssi)
			return APPS_STAY;
		s_rssi[s_peak_i] = MSS_NONE;
		bar(s_peak_i);
		s_peak_rssi = 0;
		s_peak_f = 0;
		s_peak_age = 0;
		if (s_listening) {
			RADIO_ProbeListen(0);
			s_listening = false;
			resume();
		}
		ticks();
		status();
		return APPS_STAY;
	} else
		return APPS_STAY;

	clamp_squelch();
	if (k == KEY_1 || k == KEY_7 || k == KEY_4 || k == KEY_2 || k == KEY_8 || k == KEY_ACT_UP
	    || k == KEY_ACT_DOWN) {
		if (k == KEY_1 || k == KEY_7 || k == KEY_4)
			s_fstep = span() / 2u;       /* the UV-K5: the move step follows the span */
		clamp_cur();
		relaunch();
	} else {                             /* the scale, the squelch, the modulation: the picture again at once */
		bars();
		ticks();
		labels();
		status();
	}
	return APPS_STAY;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (s_state == SP_INPUT)
		return input_key(k);
	if (s_state == SP_STILL)
		return still_key(k);
	if (s_state == SP_INFO)
		return info_key(k);
	return spectrum_key(k);
}

/* ------------------------------------------------------------------------------------------- the app */

static AppsResult_t tick(bool full)
{
	if (s_state == SP_INPUT) {
		if (full)
			input_frame();
		return APPS_STAY;
	}
	if (s_state == SP_STILL) {
		if (full)
			still_frame();
		else
			still_tick();
		return APPS_STAY;
	}
	if (s_state == SP_INFO) {
		if (full)
			info_frame();
		return APPS_STAY;
	}
	if (full)
		frame();
	sweep_tick();
	return APPS_STAY;
}

static void enter(void)
{
	s_state = SP_SPECTRUM;
	s_steps = 1;                         /* the UV-K5's defaults: 64 columns, 25 kHz steps */
	s_step = 12;
	s_fstep = span() / 2u;
	s_squelch = 150;                     /* -85 dBm */
	s_db_min = -130;
	s_db_max = -50;
	s_narrow = false;
	s_monitor = false;
	s_cur = gVfo.freq >= (uint32_t)(cols() / 2u) * step_hz() ? gVfo.freq - (uint32_t)(cols() / 2u) * step_hz() : FREQ_MIN;
	clamp_cur();
	RADIO_ProbeBegin();
	relaunch();
}

static void leave(void)
{
	RADIO_ProbeEnd();
}

USER_APP_FULL("ENH SPECTRUM", enter, key, tick, leave, true, false,
	"UP/DN  MOVE BAND\n1 7  SCAN STEP\n2 8  MOVE STEP\n3 9  SCALE TOP\n4  COLUMNS\n5  TUNE BY NO\n0  MODULATION\n6  LISTEN BW\n*  SQUELCH DOWN\n#  SQUELCH UP\nA/B  PEAK OR MONITOR\n=  STILL/INFO\nEXIT  LEAVE", 0);
