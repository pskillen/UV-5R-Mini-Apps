/* SDR: a panadapter for the UV-5R Mini, in the main screen's look. The band around a center frequency is swept and drawn
 * as a spectrum over a waterfall; a cursor picks a signal, and MENU listens to it in FM, NFM, AM or USB. Three views,
 * A/B from one to the next:
 *   PAN    the spectrum (live, average or peak hold), the squelch line, and the waterfall under it
 *   LIST   the strongest signals of the last sweeps: where, how strong, how long ago
 *   LEVEL  one frequency's level, big: S-meter, lowest, average, highest and their history (antennas, fox hunting)
 *
 * What the radio can do: the BK4819 gives a level (RSSI) for one frequency at a time, not IQ samples, so each of the
 * 64 columns is tuned and measured in turn (RADIO_ProbeRssi, 3.2 ms each: a sweep is about a quarter of a second). On
 * wide spans a column is the strongest of up to four looks across its width, as GLASS does. Listening stops the
 * sweep: the receiver is the system's own on the cursor's frequency (gVfo, RADIO_Apply), so each mode is heard as
 * the main screen hears it, and the VFO is put back as it was when the app is left.
 *
 * The tone a station sends (CTCSS or DCS) is read while listening, as the main screen does, and saved with V/M. The
 * memory channels are ticks in the line under the spectrum, blue, and frequencies skipped red: AUTO, 7 and 9 and
 * LIST pass them by. F (#, claimed from the radio) then a key gives its second job, as F does on the main screen.
 *
 * Colors: the radio's own theme (SYS_FEATURE_THEME), read when the app opens: the marked column blue with a white
 * arrow under it, the levels green, yellow and red as on the main screen. Receive only. */
#define APP_VERSION "1.5"
#define APP_AUTHOR "@cvhviz"
#include "app/userapp.h"
#include "app/appdata.h"
#include "app/input.h"
#include "app/keys.h"
#include "app/memory.h"
#include "app/scratch.h"
#include "driver/bk4819.h"
#include "driver/st7735s.h"
#include "radio/radio.h"
#include "radio/tones.h"
#include "store/channels.h"
#include "ui/helper.h"
#include "ui/screen_main.h"
#include "ui/textentry.h"
#include "ui/theme.h"

/* ------------------------------------------------------------------------------------------- layout (128 x 128) */
#define N          64u                   /* columns, 2 px each */
#define BAR_H      11u                   /* the top bar */
#define FREQ_Y     13u                   /* the cursor's frequency, twice the size */
#define TAG_Y      31u                   /* mode, trace, AUTO; the level at the right */
#define PY         41u                   /* the spectrum: y 41-76 */
#define PH         36u
#define ARROW_Y    78u                   /* the arrow under the cursor's column, its base in the line at y 79 */
#define WF_Y       81u                   /* the waterfall: y 81-111 */
#define WF_ROWS    31u
#define LINE2_Y    113u                  /* the line over the bottom text */
#define BOT_Y      117u                  /* the bottom text: the band's ends and the span, or a note */

#define SETTLE_US  3200u                 /* as SPECTRUM and ENH SPECTRUM: what RADIO_ProbeRssi needs */
#define PROBES     3u                    /* looks a tick: about 10 ms */
#define RANGE      140                   /* the spectrum's height: 70 dB (raw RSSI is 0.5 dB) */
#define LIST_N     7u
#define HIST_N     62u
#define NOTE_MS    2000u
#define QUIET_MS   1500u                 /* AUTO: this long under the squelch and the sweep goes on */
#define SKIP_MS    30000u                /* AUTO: a signal left with 7 or 9 is not taken again this long */
#define SKIP_N     8u                    /* frequencies skipped for good (F 3), kept with the settings */
#define FN_MS      3000u                 /* F waits this long for its key */
#define TONE_MS    5000u                 /* the tone is looked for this long into a signal */
#define CH_A_TICK  24u                   /* memory channels read a tick, at the start: 999 in about half a second */

enum { V_PAN, V_LIST, V_LEVEL, V_COUNT };
enum { M_NFM, M_FM, M_AM, M_USB, M_COUNT };
enum { T_LIVE, T_AVG, T_PEAK, T_COUNT };

static const char *const VIEW_NAME[V_COUNT] = { "PAN", "LIST", "LEVEL" };
static const char *const MODE_NAME[M_COUNT] = { "NFM", "FM", "AM", "USB" };
static const char *const TRACE_NAME[T_COUNT] = { "LIVE", "AVG", "PEAK" };
/* a column's width, 10 Hz: 1 kHz to 2.5 MHz, so the span is 64 kHz to 160 MHz */
static const uint32_t STEPS[] = { 100, 250, 500, 625, 1000, 1250, 2500, 5000, 6250, 10000, 25000, 31250, 50000, 100000,
	250000 };
#define STEP_N ((uint8_t)(sizeof STEPS / sizeof STEPS[0]))

/* F 4 and F 6: the bands, each with a span and the mode it is heard in (STEPS: 6250 is 4 MHz, 31250 is 20 MHz) */
typedef struct { const char *name; uint32_t center; uint8_t step, mode; } Band_t;
static const Band_t BANDS[] = {
	{ "2M 144-148",     14600000u,  8, M_NFM },
	{ "70CM 432-448",   44000000u, 10, M_NFM },
	{ "AIR 118-138",    12800000u, 11, M_AM },
	{ "MARINE 156-162", 15900000u,  9, M_FM },
	{ "WEATHER 162.4",  16247500u,  3, M_FM },
	{ "FRS GMRS 462",   46500000u,  9, M_FM },
};
#define BAND_N ((uint8_t)(sizeof BANDS / sizeof BANDS[0]))

/* ------------------------------------------------------------------------------------------- state */
typedef struct {                         /* kept in the app's own flash record (SYS_FEATURE_STORE) */
	uint32_t center;
	uint8_t  step, mode, trace, autol, view, sq;   /* sq: the squelch line, dBm + 160 */
	uint8_t  band, spare;                /* band: the last of BANDS chosen */
	uint32_t skip[SKIP_N];               /* skipped frequencies, 10 Hz; 0 empty; the newest first */
} Conf_t;
#define CONF_KEY 0x53445232u             /* "SDR2" (SDR1 had no skips, and other steps) */


static Conf_t   s_c;
typedef struct { uint32_t f, seen; uint16_t raw; } Sig_t;   /* seen: gAppsUptimeMs when last over the squelch */

/* the big parts, in the system's scratch RAM while the app is open (apps have 1536 bytes of their own) */
typedef struct {
	uint16_t raw[N];                     /* the last sweep, raw RSSI; 0: no reading (outside the radio's range) */
	uint16_t avg[N];                     /* times 4 */
	uint16_t pk[N];                      /* the peak hold */
	uint8_t  h[N], ph[N];                /* what is drawn: the level's height and the peak dot's */
	uint8_t  wf[WF_ROWS][N / 2u];        /* 4 bits a column, s_wf_top the newest row */
	Sig_t    list[LIST_N];
	uint8_t  hist[HIST_N];               /* LEVEL: dBm + 160 a sample */
	uint32_t chf[CHANNEL_COUNT];         /* the memory channels' frequencies, read a few a tick at the start */
	uint16_t o_raw[N], o_avg[N], o_pk[N];   /* zoom: the picture as it was, to rescale from */
	uint8_t  o_wf[WF_ROWS][N / 2u];
} Big_t;
static Big_t   *B;
static uint8_t  s_wf_top;
static uint8_t  s_bin, s_sub, s_cur;     /* the sweep's column and its look; the cursor */
static uint16_t s_best;                  /* the sweep's strongest so far */
static int16_t  s_floor = -1;            /* the noise floor, raw, smoothed */
static uint8_t  s_sel;                   /* LIST's row */
static uint8_t  s_hist_n;
static uint16_t s_lo, s_hi;
static uint32_t s_sum, s_cnt;
static uint16_t s_hist_ms, s_settle_ms;   /* settle: the first readings after tuning are left out */

static bool     s_listen, s_auto_live;
static uint32_t s_listen_f;
static uint16_t s_quiet_ms;
static uint32_t s_skip_f, s_skip_ms;
static Vfo_t    s_vfo;                   /* the VFO as it was: put back on leaving */

static uint16_t s_ch_read, s_ch_n;       /* channels read so far; frequencies in B->chf */
static uint32_t s_chm[2], s_skm[2];      /* the columns with a channel, and skipped, one bit each */
static bool     s_marks_dirty;
static bool     s_frozen;                /* F 1: the sweep stops, the picture stays */

static const InputFeature_t *s_in;       /* the F key, claimed; 0 on a system without it */
static bool     s_fn;                    /* F pressed: the next key does its second job */
static uint16_t s_fn_ms;

static uint16_t s_tone;                  /* the tone heard on this frequency (radio/tones.h); 0 none yet */
static uint16_t s_tone_last, s_tone_ms, s_tone_poll;
static uint8_t  s_tone_same;
static bool     s_tone_on;               /* the chip's sub-audio scan turned on by us */

static char     s_typed[9];              /* = then digits: MMM DDDDD */
static uint8_t  s_typed_n;
static bool     s_typing;

static char     s_note[22];
static uint16_t s_note_ms, s_note_color;
static uint16_t s_draw_ms;
static bool     s_redraw_text, s_wf_dirty;

/* the theme's ten colors, and the waterfall's sixteen from them */
static uint16_t C[THEME_COUNT];
static uint16_t s_pal[16];
#define C_BG     C[THEME_BG]
#define C_BAR    C[THEME_BAR]
#define C_TEXT   C[THEME_TEXT]
#define C_DIM    C[THEME_DIM]
#define C_FAINT  C[THEME_FAINT]
#define C_ACCENT C[THEME_ACCENT]
#define C_INFO   C[THEME_INFO]
#define C_RX     C[THEME_RX]
#define C_TX     C[THEME_TX]
#define C_WARN   C[THEME_WARN]

/* ------------------------------------------------------------------------------------------- small helpers */
/* num/den of the way from b to a, per RGB565 channel (screen_main.c's mix) */
static uint16_t mix(uint16_t b, uint16_t a, int num, int den)
{
	static const uint16_t MASK[3] = { 0xF800, 0x07E0, 0x001F };
	uint16_t out = 0;

	for (unsigned i = 0; i < 3; i++) {
		int cb = b & MASK[i], ca = a & MASK[i];
		out |= (uint16_t)((cb + (ca - cb) * num / den) & MASK[i]);
	}
	return out;
}

static unsigned len_of(const char *t)
{
	unsigned n = 0;
	while (t[n])
		n++;
	return n;
}

static char *put(char *o, const char *t)
{
	while (*t)
		*o++ = *t++;
	*o = 0;
	return o;
}

static char *put_num(char *o, int v)
{
	char t[8];
	unsigned n = 0, m = (unsigned)(v < 0 ? -v : v);

	if (v < 0)
		*o++ = '-';
	do
		t[n++] = (char)('0' + m % 10u);
	while ((m /= 10u) && n < sizeof t);
	while (n)
		*o++ = t[--n];
	*o = 0;
	return o;
}

/* A tag: text in a filled pill, 9 px high, the corners rounded off (the main screen's pill) */
static uint8_t pill(uint8_t x, uint8_t y, const char *text, uint16_t fill, uint16_t around)
{
	uint8_t w = (uint8_t)(6u * len_of(text) + 3u);

	if (x + w > LCD_WIDTH)
		return x;
	ST7735S_FillRect(x, y, w, 9, fill);
	UI_PrintString(text, (uint8_t)(x + 2), (uint8_t)(y + 1), C_BG, fill, 1);
	ST7735S_FillRect(x, y, 1, 1, around);
	ST7735S_FillRect((uint8_t)(x + w - 1), y, 1, 1, around);
	ST7735S_FillRect(x, (uint8_t)(y + 8), 1, 1, around);
	ST7735S_FillRect((uint8_t)(x + w - 1), (uint8_t)(y + 8), 1, 1, around);
	return (uint8_t)(x + w + 3);
}

static int dbm_of(uint16_t raw) { return (int)raw / 2 - 160; }

/* the level's color, as the main screen's signal: red from S9+20, yellow from S9, green under */
static uint16_t level_color(int dbm) { return dbm >= -73 ? C_TX : dbm >= -93 ? C_WARN : C_RX; }

/* "S9+10", "S7" */
static char *s_units(char *o, int dbm)
{
	int su = (dbm + 147) / 6;

	*o++ = 'S';
	*o++ = (char)('0' + (su < 0 ? 0 : su > 9 ? 9 : su));
	if (dbm > -93 + 9) {
		int over = (dbm + 93) / 10 * 10;
		*o++ = '+';
		o = put_num(o, over > 60 ? 60 : over);
	}
	*o = 0;
	return o;
}

/* a width in 10 Hz as "12.5K", "800K", "1.6M", "160M" */
static char *khz_text(char *o, uint32_t w)
{
	if (w >= 100000u) {                  /* 1 MHz and up */
		o = put_num(o, (int)(w / 100000u));
		if (w < 1000000u && w % 100000u >= 10000u) {
			*o++ = '.';
			*o++ = (char)('0' + w / 10000u % 10u);
		}
		*o++ = 'M';
	} else {
		o = put_num(o, (int)(w / 100u));
		if (w % 100u) {
			*o++ = '.';
			*o++ = (char)('0' + w / 10u % 10u);
			if (w % 10u)
				*o++ = (char)('0' + w % 10u);
		}
		*o++ = 'K';
	}
	*o = 0;
	return o;
}

/* "145.520" from 10 Hz: MHz with three decimals, for the band's ends */
static char *mhz3(char *o, uint32_t f)
{
	o = put_num(o, (int)(f / 100000u));
	*o++ = '.';
	*o++ = (char)('0' + f / 10000u % 10u);
	*o++ = (char)('0' + f / 1000u % 10u);
	*o++ = (char)('0' + f / 100u % 10u);
	*o = 0;
	return o;
}

static void note(const char *t, uint16_t color)
{
	unsigned i = 0;
	for (; t[i] && i < sizeof s_note - 1u; i++)
		s_note[i] = t[i];
	s_note[i] = 0;
	s_note_ms = NOTE_MS;
	s_note_color = color;
	s_redraw_text = true;
}

/* ------------------------------------------------------------------------------------------- the band */
static uint32_t step_w(void) { return STEPS[s_c.step]; }
static uint32_t span_w(void) { return step_w() * N; }
static uint32_t left_f(void) { return s_c.center - step_w() * (N / 2u); }
static uint32_t freq_at(unsigned i) { return left_f() + step_w() * i; }
static uint32_t cursor_f(void) { return s_listen ? s_listen_f : freq_at(s_cur); }

static void fit_center(void)
{
	uint32_t half = step_w() * (N / 2u);

	if (s_c.center < FREQ_MIN + half)
		s_c.center = FREQ_MIN + half;
	if (s_c.center > FREQ_MAX - half)
		s_c.center = FREQ_MAX - half;
}

static void traces_reset(void)
{
	for (unsigned i = 0; i < N; i++) {
		B->raw[i] = B->avg[i] = B->pk[i] = 0;
		B->h[i] = B->ph[i] = 0xFF;          /* drawn again */
	}
	for (unsigned r = 0; r < WF_ROWS; r++)
		for (unsigned i = 0; i < N / 2u; i++)
			B->wf[r][i] = 0;
	s_bin = s_sub = 0;
	s_best = 0;                          /* the floor is kept: the last one is a better guess than none */
	s_wf_dirty = true;
	s_marks_dirty = true;
	s_frozen = false;
}

/* a skipped frequency in [f, f + w), or within 2.5 kHz of f */
static bool skip_in(uint32_t f, uint32_t w)
{
	for (unsigned k = 0; k < SKIP_N && s_c.skip[k]; k++) {
		uint32_t x = s_c.skip[k];
		if ((x >= f && x < f + w) || (x > f ? x - f : f - x) <= 250u)
			return true;
	}
	return false;
}

static bool col_skipped(unsigned i) { return skip_in(freq_at(i), step_w()); }

#define BIT(m, i) ((m)[(i) >> 5] >> ((i) & 31u) & 1u)

/* which columns have a memory channel, and which are skipped */
static void marks(void)
{
	uint32_t l = left_f(), w = step_w();

	s_chm[0] = s_chm[1] = s_skm[0] = s_skm[1] = 0;
	for (unsigned n = 0; n < s_ch_n; n++) {
		uint32_t f = B->chf[n];
		if (f >= l && f - l < w * N) {
			unsigned i = (f - l) / w;
			s_chm[i >> 5] |= 1u << (i & 31u);
		}
	}
	for (unsigned i = 0; i < N; i++)
		if (col_skipped(i))
			s_skm[i >> 5] |= 1u << (i & 31u);
	s_marks_dirty = false;
}

/* the shown value of column i, by the trace */
static uint16_t shown_raw(unsigned i)
{
	return s_c.trace == T_PEAK ? B->pk[i] : s_c.trace == T_AVG ? (uint16_t)(B->avg[i] / 4u) : B->raw[i];
}

static int bottom_raw(void) { return (s_floor < 0 ? 100 : s_floor) - 10; }   /* 5 dB under the floor */

static uint8_t height_of(uint16_t raw)
{
	int h;

	if (!raw)
		return 0;
	h = ((int)raw - bottom_raw()) * (int)PH / RANGE;
	return (uint8_t)(h < 1 ? 1 : h > (int)PH ? PH : h);
}

/* ------------------------------------------------------------------------------------------- drawing */
static void palette(void)
{
	const ThemeFeature_t *t = (const ThemeFeature_t *)SYS_Feature(SYS_FEATURE_THEME, 1);
	static const uint16_t DEF[THEME_COUNT] = { THEME_DEFAULT_BG, THEME_DEFAULT_BAR, THEME_DEFAULT_TEXT, THEME_DEFAULT_DIM,
		THEME_DEFAULT_FAINT, THEME_DEFAULT_ACCENT, THEME_DEFAULT_INFO, THEME_DEFAULT_RX, THEME_DEFAULT_TX, THEME_DEFAULT_WARN };
	uint16_t stop[7];

	for (unsigned i = 0; i < THEME_COUNT; i++)
		C[i] = t && t->size >= 8u && t->get ? t->get(i) : DEF[i];
	/* the waterfall: the background, through the theme's blue and light blue, yellow and red, to white */
	stop[0] = C_BG;
	stop[1] = mix(C_BG, C_ACCENT, 2, 5);
	stop[2] = C_ACCENT;
	stop[3] = C_INFO;
	stop[4] = C_WARN;
	stop[5] = C_TX;
	stop[6] = C_TEXT;
	for (unsigned k = 0; k < 16u; k++) {
		unsigned pos = k * 6u * 256u / 15u, i = pos >> 8, f = pos & 255u;
		s_pal[k] = i >= 6u ? stop[6] : mix(stop[i], stop[i + 1u], (int)f, 256);
	}
}

/* What the bar and the tags last showed: they are drawn again only when it changes. Wiped and drawn ten times a
 * second while listening, they flashed. ~0: drawn next time whatever it is (after the screen was cleared). */
static uint32_t s_bar_sig = ~0u, s_tags_sig = ~0u;
static uint8_t  s_tags_x;                /* where the pills end: the level is drawn right of it */

static void draw_bar(void)
{
	char t[12];
	uint8_t x;
	const char *state;
	uint16_t fill;
	bool open = s_listen && RADIO_State() == RADIO_RX_OPEN;
	uint32_t sig = (uint32_t)s_c.view | (uint32_t)s_listen << 4 | (uint32_t)open << 5 | (uint32_t)s_frozen << 6
	               | (uint32_t)s_fn << 7;

	if (sig == s_bar_sig)
		return;
	s_bar_sig = sig;
	ST7735S_FillRect(0, 0, LCD_WIDTH, BAR_H, C_BAR);
	x = UI_PrintString("SDR", 2, 2, C_TEXT, C_BAR, 1);
	UI_PrintString(VIEW_NAME[s_c.view], (uint8_t)(x + 6), 2, C_DIM, C_BAR, 1);
	if (s_listen) {
		state = RADIO_State() == RADIO_RX_OPEN ? "RX" : "LISTEN";
		fill = RADIO_State() == RADIO_RX_OPEN ? C_RX : C_DIM;
	} else if (s_frozen) {
		state = "HOLD";
		fill = C_WARN;
	} else {
		state = "SWEEP";
		fill = C_ACCENT;
	}
	put(t, state);
	x = (uint8_t)(LCD_WIDTH - 2u - (6u * len_of(t) + 3u));
	pill(x, 1, t, fill, C_BAR);
	if (s_fn)                            /* F waits for its key, as the main screen's F */
		pill((uint8_t)(x - 12u), 1, "F", C_WARN, C_BAR);
}

/* as the main screen has it: "145.50" large, "000" small on its baseline (an 8.33 kHz airband "118.00" and "833") */
static void draw_freq(void)
{
	char b[12], big[7];
	unsigned n;
	uint8_t sx = 2u + 6u * 12u;

	if (s_typing) {
		unsigned i = 0, k = 0;
		for (; i < 9u; i++)
			b[i] = i == 3u ? '.' : k < s_typed_n ? s_typed[k++] : '_';
		b[9] = 0;
	} else
		UI_FormatFreq(b, cursor_f());
	for (n = 0; n < 6u; n++)
		big[n] = b[n];
	big[6] = 0;
	n = len_of(b + 6);
	UI_PrintString(big, 2, FREQ_Y, s_typing ? C_WARN : C_TEXT, C_BG, 2);
	ST7735S_FillRect(sx, FREQ_Y, LCD_WIDTH - sx, 8, C_BG);
	UI_PrintString(b + 6, sx, FREQ_Y + 8u, s_typing ? C_WARN : C_TEXT, C_BG, 1);
	ST7735S_FillRect((uint8_t)(sx + 6u * n), FREQ_Y + 8u, (uint8_t)(LCD_WIDTH - sx - 6u * n), 8, C_BG);
}

/* the level at the cursor, raw: the receiver's own while listening, else the last sweep's */
static uint16_t cursor_raw(void) { return s_listen ? RADIO_Rssi() : B->raw[s_cur]; }

static void draw_tags(void)
{
	char b[16], *o;
	uint8_t x = 2, tx;
	uint16_t raw = cursor_raw();
	uint16_t tone = s_listen ? s_tone : 0u;
	uint32_t sig = (uint32_t)s_c.mode | (uint32_t)s_c.trace << 2 | (uint32_t)(s_c.autol != 0) << 4 | (uint32_t)tone << 8;

	if (sig != s_tags_sig) {             /* the pills: only when one of them changes */
		s_tags_sig = sig;
		ST7735S_FillRect(0, TAG_Y, LCD_WIDTH, 9, C_BG);
		x = pill(x, TAG_Y, MODE_NAME[s_c.mode], C_INFO, C_BG);
		if (s_c.trace != T_LIVE)
			x = pill(x, TAG_Y, TRACE_NAME[s_c.trace], C_DIM, C_BG);
		if (s_c.autol)
			x = pill(x, TAG_Y, "AUTO", C_ACCENT, C_BG);
		if (tone) {                      /* the station's tone */
			char tb[8];
			x = pill(x, TAG_Y, TONE_Format(tb, tone), C_WARN, C_BG);
		}
		s_tags_x = x;
	}
	x = s_tags_x;
	/* the level, over itself: only what it no longer covers is cleared */
	b[0] = 0;
	if (raw && s_c.view != V_LEVEL) {    /* LEVEL has it big: not twice */
		o = put_num(b, dbm_of(raw));
		if ((unsigned)(LCD_WIDTH - 2u - x) >= 6u * (len_of(b) + 3u))
			put(o, "DBM");
		if ((unsigned)(LCD_WIDTH - 2u - x) < 6u * len_of(b))
			b[0] = 0;
	}
	tx = (uint8_t)(LCD_WIDTH - 2u - 6u * len_of(b));
	if (tx > x)
		ST7735S_FillRect(x, TAG_Y, (uint8_t)(tx - x), 9, C_BG);
	if (b[0]) {
		ST7735S_FillRect(tx, TAG_Y, (uint8_t)(LCD_WIDTH - tx), 1, C_BG);
		UI_PrintString(b, tx, (uint8_t)(TAG_Y + 1u), level_color(dbm_of(raw)), C_BG, 1);
	}
}

static uint8_t sq_height(void) { return height_of(s_c.sq * 2u); }

/* column i of the spectrum: its level (a green body, its top line bright), the peak hold as a gray dot, the squelch
 * line in yellow; the cursor's column blue, solid to the top half bright */
static void draw_col(unsigned i)
{
	/* the peak dot only where something stood 6 dB over the floor: on noise alone the dots would scatter into a
	 * broken line over the spectrum */
	int fl = s_floor < 0 ? 100 : s_floor;
	uint8_t x = (uint8_t)(2u * i), h = height_of(shown_raw(i));
	uint8_t ph = s_c.trace == T_LIVE && (int)B->pk[i] >= fl + 12 ? height_of(B->pk[i]) : 0;
	uint8_t sq = sq_height(), top;
	bool cur = i == s_cur && s_c.view == V_PAN;
	uint16_t above = cur ? mix(C_BG, C_ACCENT, 1, 2) : C_BG;
	uint16_t body = cur ? C_ACCENT : mix(C_BG, C_RX, 1, 3);
	bool none = !B->raw[i] && s_c.trace == T_LIVE;
	/* the top edge bright only where something stands 6 dB over the floor: the noise stays a quiet dark band */
	bool lit = (int)shown_raw(i) >= fl + 12;
	uint16_t peak = cur ? C_TEXT : lit ? C_RX : body;

	if (none)
		h = 0;
	top = (uint8_t)(PY + PH - h);
	if (h < PH)
		ST7735S_FillRect(x, PY, 2, (uint8_t)(PH - h), above);
	if (h) {
		ST7735S_FillRect(x, top, 2, 1, peak);
		if (h > 1u)
			ST7735S_FillRect(x, (uint8_t)(top + 1u), 2, (uint8_t)(h - 1u), body);
	} else
		ST7735S_FillRect(x, (uint8_t)(PY + PH - 1u), 2, 1, C_FAINT);   /* the floor */
	if (!cur && ph > h && ph <= PH)
		ST7735S_FillRect(x, (uint8_t)(PY + PH - ph), 2, 1, C_DIM);
	if (sq && sq <= PH && !cur)
		ST7735S_FillRect(x, (uint8_t)(PY + PH - sq), 2, 1, mix(C_BG, C_WARN, 2, 3));   /* one color across: solid */
	B->h[i] = h;
	B->ph[i] = ph;
}

static void draw_arrow(void)
{
	ST7735S_FillRect(0, ARROW_Y, LCD_WIDTH, 1, C_BG);
	ST7735S_FillRect(0, ARROW_Y + 1u, LCD_WIDTH, 1, C_BAR);
	if (s_c.view == V_PAN) {             /* white, its point one row under the panel, its base set into the line */
		uint8_t mx = (uint8_t)(2u * s_cur);
		if (s_marks_dirty)
			marks();
		for (unsigned i = 0; i < N; i++)   /* the ticks: a memory channel blue, skipped red */
			if (BIT(s_skm, i) || BIT(s_chm, i))
				ST7735S_FillRect((uint8_t)(2u * i), ARROW_Y, 2, 2, BIT(s_skm, i) ? C_TX : C_INFO);
		/* on a tick it takes the tick's color, so the tick is not lost under it */
		uint16_t ac = BIT(s_skm, s_cur) ? C_TX : BIT(s_chm, s_cur) ? C_INFO : C_TEXT;
		ST7735S_FillRect(mx, ARROW_Y, 2, 1, ac);
		ST7735S_FillRect(mx ? (uint8_t)(mx - 1u) : 0u, ARROW_Y + 1u, mx ? 4u : 3u, 1, ac);
	}
}

static void draw_waterfall(void)
{
	s_wf_dirty = false;
	ST7735S_SetWindow(0, WF_Y, LCD_WIDTH, WF_ROWS);
	for (unsigned y = 0; y < WF_ROWS; y++) {
		const uint8_t *r = B->wf[(s_wf_top + y) % WF_ROWS];
		for (unsigned i = 0; i < N; i++) {
			uint16_t c = s_pal[i & 1u ? r[i / 2u] >> 4 : r[i / 2u] & 15u];
			ST7735S_PushPixel(c);
			ST7735S_PushPixel(c);
		}
	}
	ST7735S_End();
}

static void draw_bottom(void)
{
	char b[24], *o;

	ST7735S_FillRect(0, BOT_Y - 1u, LCD_WIDTH, 10, C_BG);
	if (s_note_ms) {
		UI_PrintString(s_note, (uint8_t)((LCD_WIDTH - 6u * len_of(s_note)) / 2u), BOT_Y, s_note_color, C_BG, 1);
		return;
	}
	if (s_typing) {
		UI_PrintString("MENU GO  * DEL", 2, BOT_Y, C_DIM, C_BG, 1);
		return;
	}
	if (s_c.view == V_LEVEL) {
		o = put(b, "STEP ");
		khz_text(o, step_w());
		UI_PrintString(b, 2, BOT_Y, C_DIM, C_BG, 1);
		o = put(b, "SQ ");
		put_num(o, dbm_of(s_c.sq * 2u));
		UI_PrintString(b, (uint8_t)(LCD_WIDTH - 2u - 6u * len_of(b)), BOT_Y, C_DIM, C_BG, 1);
		return;
	}
	mhz3(b, left_f());
	UI_PrintString(b, 2, BOT_Y, C_DIM, C_BG, 1);
	mhz3(b, left_f() + span_w());
	UI_PrintString(b, (uint8_t)(LCD_WIDTH - 2u - 6u * len_of(b)), BOT_Y, C_DIM, C_BG, 1);
	khz_text(b, span_w());
	UI_PrintString(b, (uint8_t)((LCD_WIDTH - 6u * len_of(b)) / 2u), BOT_Y, C_TEXT, C_BG, 1);
}

static void draw_list(void)
{
	unsigned r = 0;

	if (!B->list[0].f) {
		ST7735S_FillRect(0, PY - 1u, LCD_WIDTH, WF_Y + WF_ROWS - PY + 1u, C_BG);
		UI_PrintString("NO SIGNALS YET", 22, PY + 24u, C_DIM, C_BG, 1);
		UI_PrintString("OVER THE SQUELCH", 16, PY + 36u, C_DIM, C_BG, 1);
		return;
	}
	for (; r < LIST_N && B->list[r].f; r++) {   /* each row painted over, so nothing flickers */
		uint8_t y = (uint8_t)(PY + 10u * r);
		bool sel = r == s_sel;
		uint16_t bg = sel ? mix(C_BG, C_ACCENT, 1, 3) : C_BG;
		uint32_t ago = (gAppsUptimeMs - B->list[r].seen) / 1000u;
		char b[12], t[10], *o;
		int dbm = dbm_of(B->list[r].raw);

		ST7735S_FillRect(0, y, 2, 10, sel ? C_ACCENT : C_BG);
		ST7735S_FillRect(2, y, 2, 10, bg);
		UI_PrintPadded(UI_FormatFreq(b, B->list[r].f), 4, (uint8_t)(y + 1u), sel ? C_TEXT : C_DIM, bg, 10);
		ST7735S_FillRect(64, y, 3, 10, bg);
		put_num(t, dbm);
		UI_PrintPadded(t, 67, (uint8_t)(y + 1u), level_color(dbm), bg, 4);
		if (ago < 1u)
			put(t, "NOW");
		else {                           /* how long ago: "12S", "5M" */
			o = put_num(t, (int)(ago < 60u ? ago : ago / 60u > 99u ? 99u : ago / 60u));
			put(o, ago < 60u ? "S" : "M");
		}
		ST7735S_FillRect(91, y, LCD_WIDTH - 91u, 10, bg);
		UI_PrintString(t, (uint8_t)(LCD_WIDTH - 3u - 6u * len_of(t)), (uint8_t)(y + 1u), C_DIM, bg, 1);
		ST7735S_FillRect(2, y, LCD_WIDTH - 2u, 1, bg);   /* the rows over and under the text */
		ST7735S_FillRect(2, (uint8_t)(y + 9u), LCD_WIDTH - 2u, 1, bg);
	}
	if (r < LIST_N)
		ST7735S_FillRect(0, (uint8_t)(PY + 10u * r), LCD_WIDTH, (uint8_t)(10u * (LIST_N - r)), C_BG);
}

/* LEVEL: the level big, an S-meter of 20 segments, lowest / average / highest and the history */
static void draw_level(bool full)
{
	static int shown = 1;                /* the dBm drawn big; 1: none yet */
	uint16_t raw = s_listen && !s_settle_ms ? RADIO_Rssi() : 0;
	int dbm = raw ? dbm_of(raw) : 1;
	char b[12], *o;
	uint8_t lit = 0;

	if (full) {
		ST7735S_FillRect(0, PY - 1u, LCD_WIDTH, WF_Y + WF_ROWS - PY + 1u, C_BG);
		shown = 2;
	}
	/* the number three times the size, ending at x 80; the S-units and DBM beside it */
	if (dbm != shown) {
		shown = dbm;
		if (raw) {
			unsigned w;
			put_num(b, dbm);
			w = 18u * len_of(b);
			ST7735S_FillRect(0, PY, (uint8_t)(80u - w), 24, C_BG);
			UI_PrintString(b, (uint8_t)(80u - w), PY, level_color(dbm), C_BG, 3);
			s_units(b, dbm);
			UI_PrintPadded(b, 84, PY + 2u, C_TEXT, C_BG, 7);
			UI_PrintString("DBM", 84, PY + 15u, C_DIM, C_BG, 1);
		} else {
			ST7735S_FillRect(0, PY, LCD_WIDTH, 24, C_BG);
			UI_PrintString("---", 26, PY, C_FAINT, C_BG, 3);
		}
	}
	/* S-meter: S0 at -147, S9 at -93 (segment 12), +40 at the end */
	if (raw) {
		int l = (dbm + 147) * 12 / 54;
		lit = (uint8_t)(l < 0 ? 0 : l > 20 ? 20 : l);
	}
	for (unsigned i = 0; i < 20u; i++) {
		uint16_t c = i >= 16u ? C_TX : i >= 12u ? C_WARN : C_RX;
		ST7735S_FillRect((uint8_t)(4u + 6u * i), PY + 28u, 5, 6, i < lit ? c : C_FAINT);
	}
	/* lowest, average, highest since listening began (1 starts again) */
	if (s_cnt) {
		o = put(b, "LO");
		o = put_num(o, dbm_of(s_lo));
		put(o, " ");
		UI_PrintString(b, 2, PY + 38u, C_DIM, C_BG, 1);
		o = put(b, " AV");
		o = put_num(o, dbm_of((uint16_t)(s_sum / s_cnt)));
		put(o, " ");
		UI_PrintString(b, (uint8_t)((LCD_WIDTH - 6u * len_of(b)) / 2u), PY + 38u, C_TEXT, C_BG, 1);
		o = put(b, " HI");
		put_num(o, dbm_of(s_hi));
		UI_PrintString(b, (uint8_t)(LCD_WIDTH - 2u - 6u * len_of(b)), PY + 38u, C_DIM, C_BG, 1);
	}
	/* the history: a column 2 px wide a sample, four a second, the newest at the right; 24 px for -130 to -70 dBm,
	 * its top in the level's color over a darker body, as the spectrum */
	for (unsigned i = 0; i < HIST_N; i++) {
		int v = B->hist[(s_hist_n + i) % HIST_N], hgt = v ? (v - 30) * 24 / 60 : 0;   /* dBm + 160 */
		uint8_t x = (uint8_t)(2u + 2u * i), hh = (uint8_t)(hgt < 1 ? (v ? 1 : 0) : hgt > 24 ? 24 : hgt);
		uint16_t c = level_color(v - 160);
		ST7735S_FillRect(x, PY + 47u, 2, (uint8_t)(24u - hh), C_BG);
		if (hh) {
			ST7735S_FillRect(x, (uint8_t)(PY + 47u + 24u - hh), 2, 1, c);
			if (hh > 1u)
				ST7735S_FillRect(x, (uint8_t)(PY + 48u + 24u - hh), 2, (uint8_t)(hh - 1u), mix(C_BG, c, 1, 3));
		} else
			ST7735S_FillRect(x, PY + 70u, 2, 1, C_FAINT);
	}
}

static void draw_panel(bool full)
{
	if (s_c.view == V_LIST) {
		draw_list();
		return;
	}
	if (s_c.view == V_LEVEL) {
		draw_level(full);
		return;
	}
	for (unsigned i = 0; i < N; i++)
		if (full || height_of(shown_raw(i)) != B->h[i] || i == s_cur)
			draw_col(i);
	draw_waterfall();
}

static void draw_all(void)
{
	ST7735S_FillRect(0, BAR_H, LCD_WIDTH, LCD_HEIGHT - BAR_H, C_BG);
	s_bar_sig = s_tags_sig = ~0u;        /* drawn whatever they showed */
	draw_bar();
	draw_freq();
	draw_tags();
	draw_arrow();
	ST7735S_FillRect(0, LINE2_Y, LCD_WIDTH, 1, C_BAR);
	draw_panel(true);
	draw_bottom();
	s_redraw_text = false;
}

/* ------------------------------------------------------------------------------------------- the sweep */
static void wf_row(void)
{
	int fl = s_floor < 0 ? 100 : s_floor;

	s_wf_top = (uint8_t)((s_wf_top + WF_ROWS - 1u) % WF_ROWS);
	for (unsigned i = 0; i < N; i++) {
		int v = B->raw[i] ? ((int)B->raw[i] - fl + 2) / 4 : 0;   /* 2 dB a color, from the floor up */
		uint8_t *p = &B->wf[s_wf_top][i / 2u];
		v = v < 0 ? 0 : v > 15 ? 15 : v;
		*p = (uint8_t)(i & 1u ? (*p & 15u) | v << 4 : (*p & 0xF0u) | v);
	}
}

/* the floor: the sweep's lowest quarter, followed slowly */
static void floor_update(void)
{
	uint16_t t[N];
	unsigned n = 0, k;

	for (unsigned i = 0; i < N; i++)
		if (B->raw[i])
			t[n++] = B->raw[i];
	if (n < 4u)
		return;
	k = n / 4u;
	for (unsigned i = 0; i <= k; i++)    /* a selection: t[k] is the k-th smallest */
		for (unsigned j = i + 1u; j < n; j++)
			if (t[j] < t[i]) {
				uint16_t x = t[i];
				t[i] = t[j];
				t[j] = x;
			}
	s_floor = s_floor < 0 ? (int16_t)t[k] : (int16_t)(s_floor + ((int)t[k] - s_floor) / 4);
}

/* the strongest of each part over the squelch, with when it was last there; the newest first, then the strongest */
static void list_update(void)
{
	uint32_t now = gAppsUptimeMs;

	for (unsigned i = 0; i < N; i++) {
		uint16_t v = B->raw[i];
		uint32_t f = freq_at(i);
		unsigned r, w;

		if (v < s_c.sq * 2u || (i && B->raw[i - 1u] > v) || (i + 1u < N && B->raw[i + 1u] >= v) || col_skipped(i))
			continue;                    /* not over the squelch, not the top of its hump, or skipped */
		for (r = 0; r < LIST_N && B->list[r].f; r++)
			if ((B->list[r].f > f ? B->list[r].f - f : f - B->list[r].f) <= step_w())
				break;
		if (r >= LIST_N || !B->list[r].f) {   /* new: in an empty row, or in place of the oldest */
			for (w = 0, r = 0; r < LIST_N; r++) {
				if (!B->list[r].f) {
					w = r;
					break;
				}
				if (now - B->list[r].seen > now - B->list[w].seen)
					w = r;
			}
			r = w;
		}
		B->list[r].f = f;
		B->list[r].raw = v;
		B->list[r].seen = now;
	}
	for (unsigned i = 1; i < LIST_N; i++)
		for (unsigned j = i; j && B->list[j].f && (!B->list[j - 1u].f || B->list[j].seen > B->list[j - 1u].seen
		     || (B->list[j].seen == B->list[j - 1u].seen && B->list[j].raw > B->list[j - 1u].raw)); j--) {
			Sig_t x = B->list[j];
			B->list[j] = B->list[j - 1u];
			B->list[j - 1u] = x;
		}
}

static void listen_on(uint32_t f);

/* Where in [lo, hi] a signal really is: the middle between its -6 dB points, rounded to 1.25 kHz. One pass of up to
 * 48 looks finds the strongest and the run around it down to 6 dB under it; on a wide range, where the looks are
 * more than 2.5 kHz apart, each edge is then found to 2.5 kHz by halving the gap it lies in. A strong signal close
 * by fills the level reading flat over tens of kHz: the first column at the most was its low edge (443.345 for
 * 443.3775). The looks are on the 2.5 kHz grid most channels are on. The receiver must be the sweep's (not
 * listening). About 0.1 s, 0.2 s on the widest spans. Nothing over the squelch, and it stays at was. */
static uint16_t look(uint32_t f) { return FREQ_OK(f) ? RADIO_ProbeRssi(f, SETTLE_US) : 0u; }

static uint32_t refine(uint32_t lo, uint32_t hi, uint32_t was)
{
	uint16_t v[48], thr;
	uint32_t sp = 250u, n, a, b, left, right;
	unsigned km = 0, l, rr;

	lo = lo / 250u * 250u;
	if ((hi - lo) / sp + 1u > 48u)
		sp = ((hi - lo) / 47u + 249u) / 250u * 250u;
	n = (hi - lo) / sp + 1u;
	if (n > 48u)
		n = 48u;
	for (unsigned k = 0; k < n; k++) {
		v[k] = look(lo + sp * k);
		if (v[k] > v[km])
			km = k;
	}
	if (v[km] < s_c.sq * 2u)
		return was;
	thr = (uint16_t)(v[km] > 12u ? v[km] - 12u : 0u);   /* 6 dB under the strongest, in half-dB steps */
	for (l = km; l && v[l - 1u] >= thr; l--)
		;
	for (rr = km; rr + 1u < n && v[rr + 1u] >= thr; rr++)
		;
	left = lo + sp * l;
	right = lo + sp * rr;
	if (sp > 250u) {                     /* each edge to 2.5 kHz: it lies between a look under and one over */
		if (l) {
			for (a = left - sp, b = left; b - a > 250u;) {
				uint32_t m = (a + (b - a) / 2u) / 250u * 250u;
				if (m <= a)
					m = a + 250u;
				if (look(m) >= thr)
					b = m;
				else
					a = m;
			}
			left = b;
		}
		if (rr + 1u < n) {
			for (a = right, b = right + sp; b - a > 250u;) {
				uint32_t m = (a + (b - a) / 2u) / 250u * 250u;
				if (m <= a)
					m = a + 250u;
				if (look(m) >= thr)
					a = m;
				else
					b = m;
			}
			right = a;
		}
	}
	return (left + (right - left) / 2u + 62u) / 125u * 125u;
}

/* the signal that column i is part of: the columns beside it within 2 dB and over the squelch, looked at closely */
static uint32_t peak_freq(unsigned i)
{
	unsigned l = i, rr = i;
	uint32_t w = step_w(), lo;

	while (l && B->raw[l - 1u] + 4u >= B->raw[i] && B->raw[l - 1u] >= s_c.sq * 2u)
		l--;
	while (rr + 1u < N && B->raw[rr + 1u] + 4u >= B->raw[i] && B->raw[rr + 1u] >= s_c.sq * 2u)
		rr++;
	lo = freq_at(l);
	lo = lo > w / 2u ? lo - w / 2u : lo;    /* half a column out either side: a signal on a column's edge */
	return refine(lo, freq_at(rr) + w + w / 2u, freq_at(i));
}

/* the cursor on the column of f, when it is in the band shown */
static void cursor_on(uint32_t f)
{
	if (f >= left_f() && f - left_f() < span_w())
		s_cur = (uint8_t)((f - left_f()) / step_w());
}

static void sweep_done(void)
{
	floor_update();
	wf_row();
	list_update();
	if (s_c.autol && !s_typing && s_c.view != V_LEVEL) {   /* AUTO: the strongest over the squelch is heard */
		unsigned best = N;
		for (unsigned i = 0; i < N; i++) {
			uint32_t f = freq_at(i);
			if (B->raw[i] >= s_c.sq * 2u && (best == N || B->raw[i] > B->raw[best]) && !col_skipped(i)
			    && !(s_skip_ms && (f > s_skip_f ? f - s_skip_f : s_skip_f - f) <= step_w()))
				best = i;
		}
		if (best < N) {
			uint32_t f = peak_freq(best);   /* where it really is, not its column's low edge */
			s_cur = (uint8_t)best;
			cursor_on(f);
			s_auto_live = true;
			listen_on(f);
		}
	}
}

/* PROBES looks: a column is the strongest of up to four looks across it on wide spans */
static void sweep_tick(void)
{
	unsigned looks = step_w() >= 10000u ? (step_w() >= 100000u ? 4u : 2u) : 1u;

	for (unsigned n = 0; n < PROBES && !s_listen; n++) {
		uint32_t f = freq_at(s_bin) + step_w() * s_sub / looks;
		uint16_t r = FREQ_OK(f) ? RADIO_ProbeRssi(f, SETTLE_US) : 0;

		if (r > s_best || !s_sub)
			s_best = s_sub ? (r > s_best ? r : s_best) : r;
		if (++s_sub < looks)
			continue;
		s_sub = 0;
		r = s_best;
		B->raw[s_bin] = r;
		B->avg[s_bin] = B->avg[s_bin] ? (uint16_t)(B->avg[s_bin] - B->avg[s_bin] / 4u + r) : (uint16_t)(r * 4u);
		if (r > B->pk[s_bin])
			B->pk[s_bin] = r;
		else if (s_c.trace == T_LIVE && B->pk[s_bin] > r)   /* the peak dot falls back in LIVE: an eighth of the way a sweep, */
			B->pk[s_bin] = (uint16_t)(B->pk[s_bin] - ((B->pk[s_bin] - r) / 8u ? (B->pk[s_bin] - r) / 8u : 1u));   /* gone in seconds */
		if (s_c.view == V_PAN && s_floor >= 0)   /* the first sweep is only measured: drawn against a guessed */
			draw_col(s_bin);                         /* floor it stood taller, then dropped */
		if (++s_bin >= N) {
			bool first = s_floor < 0;
			s_bin = 0;
			sweep_done();
			if (s_c.view == V_PAN) {
				if (first)
					for (unsigned i = 0; i < N; i++)
						draw_col(i);
				draw_waterfall();
			}
			else if (s_c.view == V_LIST)
				draw_list();
			if (!s_listen)
				draw_tags();
		}
	}
}

/* ------------------------------------------------------------------------------------------- listening */
/* The tone: the chip's sub-audio scan (REG_51 = 0x0300, as the system's own look when the squelch opens) read every
 * 100 ms while a signal is heard, until the same tone is read twice; then the scan is off again. The system looks
 * the same way for its first 3 s: if it turns the scan off before we have the tone, we turn it on again. */
static void tone_off(void)
{
	if (s_tone_on)
		BK4819_WriteRegister(0x51, 0x0000);
	s_tone_on = false;
}

static void tone_reset(void)
{
	tone_off();
	s_tone = s_tone_last = 0;
	s_tone_ms = s_tone_poll = 0;
	s_tone_same = 0;
}

static void tone_tick(uint16_t ms)
{
	uint32_t v;
	uint16_t t = 0;

	if (RADIO_State() != RADIO_RX_OPEN || !gVfo.squelch) {   /* no signal, or noise (squelch 0) would read as tones */
		tone_off();
		s_tone_ms = 0;
		s_tone_same = 0;
		return;
	}
	if (s_tone || s_tone_ms >= TONE_MS) {
		tone_off();
		return;
	}
	s_tone_ms = (uint16_t)(s_tone_ms + ms);
	if ((s_tone_poll = (uint16_t)(s_tone_poll + ms)) < 100u)
		return;
	s_tone_poll = 0;
	if (BK4819_ReadRegister(0x51) != 0x0300u) {
		BK4819_WriteRegister(0x51, 0x0300);
		s_tone_on = true;
		return;
	}
	switch (BK4819_CssScanRead(&v)) {
	case BK4819_TONE_CTCSS: t = TONE_FromCtcss(v); break;
	case BK4819_TONE_DCS_N: t = TONE_FromDcsWord(v); break;
	default: break;
	}
	s_tone_same = t && t == s_tone_last ? (uint8_t)(s_tone_same + 1u) : t ? 1u : 0u;
	s_tone_last = t;
	if (s_tone_same >= 2u) {
		s_tone = t;
		tone_off();
		s_redraw_text = true;
	}
}

static void listen_on(uint32_t f)
{
	if (!FREQ_OK(f))
		return;
	if (!s_listen)
		RADIO_ProbeEnd();                /* the receiver is the system's again (it tunes to gVfo) */
	s_listen = true;
	s_listen_f = f;
	s_quiet_ms = 0;
	tone_reset();
	gVfo.freq = f;
	gVfo.tx_freq = 0;
	gVfo.rx_tone = 0;                    /* everything heard, no tone needed */
	gVfo.wfm = false;
	gVfo.mod = s_c.mode == M_AM ? MOD_AM : s_c.mode == M_USB ? MOD_USB : MOD_FM;
	gVfo.narrow = s_c.mode == M_NFM;
	RADIO_Apply();
	s_cnt = s_sum = 0;
	s_lo = 0xFFFF;
	s_hi = 0;
	s_settle_ms = 300u;
	s_redraw_text = true;
}

static void listen_off(void)
{
	if (!s_listen)
		return;
	tone_reset();
	s_listen = s_auto_live = false;
	RADIO_ProbeBegin();
	s_bin = s_sub = 0;
	s_redraw_text = true;
}

static void listen_tick(void)
{
	uint16_t r = RADIO_Rssi();

	tone_tick(gAppTickMs);
	if (s_settle_ms) {
		s_settle_ms = s_settle_ms > gAppTickMs ? (uint16_t)(s_settle_ms - gAppTickMs) : 0u;
		return;
	}
	if (r) {
		if (r < s_lo)
			s_lo = r;
		if (r > s_hi)
			s_hi = r;
		s_sum += r;
		s_cnt++;
	}
	if ((s_hist_ms += gAppTickMs) >= 250u) {   /* LEVEL's history: four samples a second */
		s_hist_ms = 0;
		B->hist[s_hist_n] = (uint8_t)(r / 2u);
		s_hist_n = (uint8_t)((s_hist_n + 1u) % HIST_N);
	}
	if (s_auto_live) {                   /* AUTO: gone quiet a while, the sweep goes on */
		if (r < s_c.sq * 2u && RADIO_State() != RADIO_RX_OPEN) {
			if ((s_quiet_ms += gAppTickMs) >= QUIET_MS)
				listen_off();
		} else
			s_quiet_ms = 0;
	}
}

/* ------------------------------------------------------------------------------------------- the keys */
static void moved(bool keep_traces)
{
	fit_center();
	if (!keep_traces)
		traces_reset();
	s_redraw_text = true;
	if (s_c.view == V_PAN && keep_traces)
		for (unsigned i = 0; i < N; i++)
			B->h[i] = 0xFF;
}

/* the band moved k columns up (k < 0: down): what was measured slides over with it, and the new edge is measured next */
static void shift_cols(int k)
{
	if (k >= (int)N || -k >= (int)N) {
		traces_reset();
		return;
	}
	for (unsigned n = 0; n < N; n++) {
		unsigned i = k > 0 ? n : N - 1u - n;   /* the order that reads each source before it is written */
		int from = (int)i + k;
		bool in = from >= 0 && from < (int)N;
		B->raw[i] = in ? B->raw[from] : 0;
		B->avg[i] = in ? B->avg[from] : 0;
		B->pk[i] = in ? B->pk[from] : 0;
		B->h[i] = 0xFF;
		s_wf_dirty = true;
		s_marks_dirty = true;
		for (unsigned y = 0; y < WF_ROWS; y++) {
			uint8_t *row = B->wf[y], v = in ? (uint8_t)(from & 1 ? row[from / 2] >> 4 : row[from / 2] & 15u) : 0u;
			row[i / 2u] = (uint8_t)(i & 1u ? (row[i / 2u] & 15u) | v << 4 : (row[i / 2u] & 0xF0u) | v);
		}
	}
	s_bin = s_sub = 0;
	s_frozen = false;
}

/* the center moved to c: slid when it moved by whole columns, else measured again */
static void recenter(uint32_t c)
{
	uint32_t was = s_c.center;
	int32_t d;

	s_c.center = c;
	fit_center();
	d = (int32_t)(s_c.center - was);
	if (d % (int32_t)step_w())
		traces_reset();
	else
		shift_cols(d / (int32_t)step_w());
	s_redraw_text = true;
}

static void cursor_to(int i)
{
	if (i < 0) {                         /* past the edge: the band slides a column */
		recenter(s_c.center - step_w());
		i = 0;
	} else if (i >= (int)N) {
		recenter(s_c.center + step_w());
		i = N - 1;
	}
	unsigned old = s_cur;
	s_cur = (uint8_t)i;
	if (s_c.view == V_PAN) {
		draw_col(old);
		draw_col(s_cur);
		draw_arrow();
	}
	draw_freq();
	draw_tags();
}

static uint8_t wf_get(const uint8_t *row, unsigned i) { return (uint8_t)(i & 1u ? row[i / 2u] >> 4 : row[i / 2u] & 15u); }

static void wf_put(uint8_t *row, unsigned i, uint8_t v)
{
	row[i / 2u] = (uint8_t)(i & 1u ? (row[i / 2u] & 15u) | v << 4 : (row[i / 2u] & 0xF0u) | v);
}

/* The band was ol + ow * i and is left_f() + step_w() * i now: the picture is rescaled, not measured again. A new
 * column takes the strongest of the old ones it covers (zooming out), or the old one it lies in (zooming in); one
 * the old band did not reach starts empty. The sweep then measures each column again, starting over. */
static void rescale(uint32_t ol, uint32_t ow)
{
	uint32_t nl = left_f(), nw = step_w();

	for (unsigned i = 0; i < N; i++) {
		B->o_raw[i] = B->raw[i];
		B->o_avg[i] = B->avg[i];
		B->o_pk[i] = B->pk[i];
	}
	for (unsigned y = 0; y < WF_ROWS; y++)
		for (unsigned k = 0; k < N / 2u; k++)
			B->o_wf[y][k] = B->wf[y][k];
	for (unsigned i = 0; i < N; i++) {
		int32_t a = (int32_t)(nl + nw * i - ol), b = a + (int32_t)nw;   /* the new column, from the old band's left */
		int32_t j0 = a >= 0 ? a / (int32_t)ow : -((-a + (int32_t)ow - 1) / (int32_t)ow);
		int32_t j1 = b > 0 ? (b + (int32_t)ow - 1) / (int32_t)ow - 1 : -1;
		uint16_t rw = 0, av = 0, pk = 0;
		uint8_t w[WF_ROWS] = { 0 };

		if (j0 < 0)
			j0 = 0;
		if (j1 > (int32_t)N - 1)
			j1 = (int32_t)N - 1;
		for (int32_t j = j0; j <= j1; j++) {
			if (B->o_raw[j] > rw)
				rw = B->o_raw[j];
			if (B->o_avg[j] > av)
				av = B->o_avg[j];
			if (B->o_pk[j] > pk)
				pk = B->o_pk[j];
			for (unsigned y = 0; y < WF_ROWS; y++)
				if (wf_get(B->o_wf[y], (unsigned)j) > w[y])
					w[y] = wf_get(B->o_wf[y], (unsigned)j);
		}
		B->raw[i] = rw;
		B->avg[i] = av;
		B->pk[i] = pk;
		B->h[i] = B->ph[i] = 0xFF;
		for (unsigned y = 0; y < WF_ROWS; y++)
			wf_put(B->wf[y], i, w[y]);
	}
	s_bin = s_sub = 0;
	s_best = 0;
	s_frozen = false;                    /* the empty edges have to be measured */
	s_wf_dirty = true;
	s_marks_dirty = true;
}

static void zoom(int dir)
{
	uint32_t f = freq_at(s_cur), ol = left_f(), ow = step_w();
	int s = (int)s_c.step + dir;
	char b[16], *o;

	if (s < 0 || s >= STEP_N)
		return;
	s_c.step = (uint8_t)s;
	s_c.center = f;                      /* zoom about the cursor */
	fit_center();
	rescale(ol, ow);
	s_cur = (uint8_t)(f >= left_f() && f - left_f() < span_w() ? (f - left_f()) / step_w() : N / 2u);
	s_redraw_text = true;
	o = put(b, "SPAN ");
	khz_text(o, span_w());
	note(b, C_INFO);
}

/* the next signal over the squelch from the cursor that way, in the last sweep */
static bool seek(int dir)
{
	int i = (int)s_cur + dir;

	if (B->raw[s_cur] >= s_c.sq * 2u)    /* past the rest of the signal the cursor is on: not its other edge */
		while (i >= 0 && i < (int)N && B->raw[i] >= s_c.sq * 2u)
			i += dir;
	for (; i >= 0 && i < (int)N; i += dir)
		if (B->raw[i] >= s_c.sq * 2u && (!i || B->raw[i - 1] <= B->raw[i]) && (i + 1 >= (int)N || B->raw[i + 1] <= B->raw[i])
		    && !col_skipped((unsigned)i)) {
			cursor_to(i);
			return true;
		}
	return false;
}

static void save_channel(uint32_t f)
{
	const MemoryFeature_t *m = (const MemoryFeature_t *)SYS_Feature(SYS_FEATURE_MEMORY, MEMORY_FEATURE_REV);
	Channel_t ch;
	char b[22], *o;

	if (!m || m->size < sizeof *m) {
		note("SYSTEM TOO OLD", C_TX);
		return;
	}
	if (f > FREQ_SAVED_MAX) {
		note("NOT ABOVE 999 MHZ", C_TX);
		return;
	}
	for (uint16_t n = 0; n < CHANNEL_COUNT; n++) {
		if (CHANNEL_Load(n, &ch))
			continue;
		memset(&ch, 0, sizeof ch);
		ch.rx = f;
		ch.tx = 0;                       /* receive only: a find, not a channel to send on */
		ch.narrow = s_c.mode == M_NFM;
		ch.scan = true;
		ch.has_ext = true;
		ch.mod = (uint8_t)(s_c.mode == M_AM ? MOD_AM : s_c.mode == M_USB ? MOD_USB : MOD_FM);
		ch.step = s_vfo.step;
		ch.squelch = s_vfo.squelch;
		ch.rx_tone = s_listen && f == s_listen_f ? s_tone : 0;   /* the station's tone, as heard */
		if (!m->save(n, &ch)) {
			note("NOT SAVED", C_TX);
			return;
		}
		if (s_ch_n < CHANNEL_COUNT)
			B->chf[s_ch_n++] = f;            /* its tick */
		s_marks_dirty = true;
		o = put(b, "SAVED CH ");
		o = put_num(o, n + 1);
		if (ch.rx_tone) {
			o = put(o, "  ");
			TONE_Format(o, ch.rx_tone);
		}
		note(b, C_RX);
		return;
	}
	note("CHANNELS FULL", C_TX);
}

static void typing_end(bool use)
{
	s_typing = false;
	gTextActive = false;
	if (use && s_typed_n) {
		uint32_t f = 0;
		for (unsigned i = 0; i < 8u; i++)
			f = f * 10u + (uint32_t)(i < s_typed_n ? s_typed[i] - '0' : 0);
		if (FREQ_OK(f)) {
			listen_off();
			s_c.center = f;
			s_cur = N / 2u;
			moved(false);
		} else
			note("NOT IN RANGE", C_TX);
	}
	s_redraw_text = true;
}

static AppsResult_t key_typing(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (d >= 0) {
		if (s_typed_n < 8u)
			s_typed[s_typed_n++] = (char)('0' + d);
		if (s_typed_n == 8u)
			typing_end(true);
	} else if (k == KEY_STAR) {
		if (s_typed_n)
			s_typed_n--;
	} else if (k == KEY_ACT_MENU || k == KEY_EQUALS)
		typing_end(true);
	else if (k == KEY_ACT_EXIT)
		typing_end(false);
	draw_freq();
	return APPS_STAY;
}

static void retune(int32_t by)
{
	uint32_t f = (uint32_t)((int32_t)s_listen_f + by);

	if (!FREQ_OK(f))
		return;
	s_listen_f = f;
	gVfo.freq = f;
	RADIO_Apply();
	tone_reset();
	if (f < left_f())                    /* off the band shown: it slides along */
		recenter(s_c.center - step_w() * ((left_f() - f) / step_w() + 1u));
	else if (f >= left_f() + span_w())
		recenter(s_c.center + step_w() * ((f - left_f() - span_w()) / step_w() + 1u));
	s_cur = (uint8_t)((f - left_f()) / step_w());
	if (s_cur >= N)
		s_cur = N - 1u;
	draw_freq();
}

static void squelch_to(int sq, bool auto_sq)
{
	char b[22], *o;

	s_c.sq = (uint8_t)(sq < 20 ? 20 : sq > 120 ? 120 : sq);   /* -140 to -40 dBm */
	o = put(b, auto_sq ? "AUTO SQ " : "SQUELCH ");
	o = put_num(o, dbm_of(s_c.sq * 2u));
	put(o, "DBM");
	note(b, C_WARN);
	moved(true);
}

/* F 3: the frequency to skip, or not: LIST's row, the one heard, or the cursor's column */
static void skip_toggle(void)
{
	bool list = s_c.view == V_LIST && B->list[s_sel].f;
	uint32_t f = list ? B->list[s_sel].f : s_listen ? s_listen_f : freq_at(s_cur);
	uint32_t w = s_listen && !list ? 1u : step_w();
	unsigned n = 0, had = 0;
	char b[22], fb[12];

	for (unsigned k = 0; k < SKIP_N; k++) {   /* the ones there go: unskipped */
		uint32_t x = s_c.skip[k];
		had += x ? 1u : 0u;
		if (x && !((x >= f && x < f + w) || (x > f ? x - f : f - x) <= 250u))
			s_c.skip[n++] = x;
	}
	for (unsigned k = n; k < SKIP_N; k++)
		s_c.skip[k] = 0;
	if (n < had)
		note("UNSKIPPED", C_INFO);
	else {                             /* new: the first, the oldest out if all are taken */
		for (unsigned k = SKIP_N - 1u; k; k--)
			s_c.skip[k] = s_c.skip[k - 1u];
		s_c.skip[0] = f;
		n = 0;
		for (unsigned r = 0; r < LIST_N; r++)   /* out of LIST too */
			if (B->list[r].f && !skip_in(B->list[r].f, step_w()))
				B->list[n++] = B->list[r];
		for (; n < LIST_N; n++)
			B->list[n].f = 0;
		s_sel = 0;
		put(put(b, "SKIP "), UI_FormatFreq(fb, f));
		note(b, C_TX);
		if (s_listen && skip_in(s_listen_f, 1u) && s_c.view != V_LEVEL)
			listen_off();                /* on with the sweep, and AUTO passes it by */
	}
	s_marks_dirty = true;
	if (s_c.view == V_LIST)
		draw_list();
}

static void band_go(int dir)
{
	const Band_t *b;

	s_c.band = (uint8_t)((s_c.band + BAND_N + (unsigned)dir) % BAND_N);
	b = &BANDS[s_c.band];
	listen_off();
	s_c.center = b->center;
	s_c.step = b->step;
	s_c.mode = b->mode;
	s_cur = N / 2u;
	s_c.view = V_PAN;                    /* the new band seen at once */
	moved(false);
	note(b->name, C_INFO);
	draw_all();
}

/* the second jobs, after F; false: none, the key does its first */
static bool key_fn(KEY_Code_t k)
{
	switch (k) {
	case KEY_ACT_UP:
	case KEY_ACT_DOWN:
		squelch_to((int)s_c.sq + (k == KEY_ACT_UP ? 3 : -3), false);   /* 3 dB */
		return true;
	case KEY_1:
		if (s_listen) {
			note("NOT WHILE LISTENING", C_DIM);
			return true;
		}
		s_frozen = !s_frozen;
		note(s_frozen ? "HOLD: SWEEP STOPPED" : "SWEEPING", C_INFO);
		return true;
	case KEY_3: skip_toggle(); return true;
	case KEY_0:
		for (unsigned i = 0; i < SKIP_N; i++)
			s_c.skip[i] = 0;
		s_marks_dirty = true;
		note("SKIPS CLEARED", C_INFO);
		return true;
	case KEY_4: band_go(-1); return true;
	case KEY_6: band_go(+1); return true;
	case KEY_ACT_EXIT: return true;     /* F let go */
	default: return false;
	}
}

static AppsResult_t key(KEY_Code_t k)
{
	if (!B)
		return APPS_EXIT;
	k = KEY_BASE(k);
	if (s_typing)
		return key_typing(k);
	if (s_fn) {
		s_fn = false;
		draw_bar();
		if (key_fn(k)) {
			s_redraw_text = true;
			return APPS_STAY;
		}
	}
	switch (k) {
	case KEY_ACT_EXIT:                   /* leaves from any view; it opens again in the one left (MENU stops listening) */
		return APPS_EXIT;
	case KEY_ACT_UP:
	case KEY_ACT_DOWN: {
		int dir = k == KEY_ACT_UP ? 1 : -1;
		if (s_c.view == V_LIST) {
			if (dir > 0 ? s_sel > 0 : s_sel + 1u < LIST_N && B->list[s_sel + 1u].f)
				s_sel = (uint8_t)(s_sel - dir);
			draw_list();
			return APPS_STAY;
		}
		if (s_listen) {
			retune(dir * (int32_t)step_w());
			s_auto_live = false;
		} else
			cursor_to((int)s_cur + dir);
		return APPS_STAY;
	}
	case KEY_4:
	case KEY_6: {
		int dir = k == KEY_6 ? 1 : -1;
		if (s_listen) {                  /* fine: a tenth of a column, 100 Hz at least (USB) */
			uint32_t fine = step_w() / 10u < 10u ? 10u : step_w() / 10u;
			retune(dir * (int32_t)fine);
			return APPS_STAY;
		}
		recenter((uint32_t)((int32_t)s_c.center + dir * (int32_t)(span_w() / 4u)));
		break;
	}
	case KEY_2: zoom(-1); break;
	case KEY_8: zoom(+1); break;
	case KEY_5:
		if (!s_listen) {
			recenter(freq_at(s_cur));
			s_cur = N / 2u;
		}
		break;
	case KEY_7:
	case KEY_9: {
		int dir = k == KEY_9 ? 1 : -1;
		if (s_listen) {                  /* listening: on to the next signal of the last sweep (AUTO leaves this one) */
			uint32_t was = s_listen_f;
			s_skip_f = was;
			s_skip_ms = SKIP_MS;
			listen_off();
			if (seek(dir)) {
				uint32_t f = peak_freq(s_cur);
				cursor_on(f);
				listen_on(f);
			}
			break;
		}
		if (!seek(dir))
			note("NO SIGNAL THAT WAY", C_DIM);
		return APPS_STAY;
	}
	case KEY_0:
		s_c.mode = (uint8_t)((s_c.mode + 1u) % M_COUNT);
		if (s_listen)
			listen_on(s_listen_f);
		draw_tags();
		return APPS_STAY;
	case KEY_1:
		if (s_c.view == V_LEVEL) {
			s_cnt = s_sum = 0;
			s_lo = 0xFFFF;
			s_hi = 0;
			for (unsigned i = 0; i < HIST_N; i++)
				B->hist[i] = 0;
			note("RESET", C_INFO);
			break;
		}
		s_c.trace = (uint8_t)((s_c.trace + 1u) % T_COUNT);
		for (unsigned i = 0; i < N; i++)
			B->pk[i] = s_c.trace == T_PEAK ? 0 : B->pk[i];
		note(TRACE_NAME[s_c.trace], C_INFO);
		moved(true);
		break;
	case KEY_3:
		s_c.autol = !s_c.autol;
		if (!s_c.autol)
			s_auto_live = false;
		note(s_c.autol ? "AUTO LISTEN ON" : "AUTO LISTEN OFF", C_INFO);
		break;
	case KEY_STAR:
		if (!s_in) {                     /* no F of our own: * and # (the radio's F with DN and UP) step it */
			squelch_to((int)s_c.sq - 3, false);
			break;
		}
		if (s_floor < 0) {
			note("NO SWEEP YET", C_DIM);
			return APPS_STAY;
		}
		squelch_to((s_floor + 20) / 2, true);   /* 10 dB over the noise floor */
		break;
	case KEY_HASH:
		squelch_to((int)s_c.sq + 3, false);
		break;
	case KEY_ACT_MENU:
		if (s_c.view == V_LIST) {
			if (!B->list[s_sel].f)
				return APPS_STAY;
			uint32_t f = B->list[s_sel].f;
			if (f < left_f() || f >= left_f() + span_w()) {
				s_c.center = f;
				moved(false);
			}
			s_cur = N / 2u;
			cursor_on(f);
			if (!s_listen)               /* where it really is: the whole signal its column is part of, looked at closely */
				f = peak_freq(s_cur);
			cursor_on(f);
			s_c.view = V_PAN;
			listen_on(f);
			draw_all();
			return APPS_STAY;
		}
		if (s_listen && s_c.view == V_PAN)
			listen_off();
		else if (!s_listen)
			listen_on(freq_at(s_cur));
		s_auto_live = false;
		break;
	case KEY_ACT_VM:
		save_channel(s_c.view == V_LIST && B->list[s_sel].f ? B->list[s_sel].f : cursor_f());
		break;
	case KEY_ACT_AB:
		s_c.view = (uint8_t)((s_c.view + 1u) % V_COUNT);
		if (s_c.view == V_LEVEL && !s_listen)
			listen_on(freq_at(s_cur));   /* LEVEL hears the cursor's frequency all the time */
		else if (s_c.view == V_PAN && s_listen && !s_auto_live)
			listen_off();
		s_sel = 0;
		draw_all();
		return APPS_STAY;
	case KEY_EQUALS:
		s_typing = true;
		s_typed_n = 0;
		gTextActive = true;              /* # and * are this app's while typing */
		draw_freq();
		s_redraw_text = true;
		return APPS_STAY;
	default:
		return APPS_STAY;
	}
	s_redraw_text = true;
	return APPS_STAY;
}

/* ------------------------------------------------------------------------------------------- the app */
static void conf_default(void)
{
	s_c.center = gVfo.freq;
	s_c.step = 5;                        /* 12.5 kHz: 800 kHz shown */
	s_c.mode = gVfo.mod == MOD_AM ? M_AM : gVfo.mod == MOD_USB ? M_USB : gVfo.narrow ? M_NFM : M_FM;
	s_c.trace = T_LIVE;
	s_c.autol = 0;
	s_c.view = V_PAN;
	s_c.sq = 60;                         /* dBm + 160: -100 dBm */
	s_c.band = 0;
	for (unsigned i = 0; i < SKIP_N; i++)
		s_c.skip[i] = 0;
}

static void enter(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);
	uint32_t room = 0;

	palette();
	B = (Big_t *)SCRATCH_Get(&room);
	if (!B || room < sizeof *B)
		B = 0;                           /* no room: tick says so, any key leaves */
	s_vfo = gVfo;
	if (!B)
		return;
	if (!(st && st->size >= 12u && st->load && st->load(CONF_KEY, &s_c, sizeof s_c) == sizeof s_c)
	    || s_c.step >= STEP_N || s_c.mode >= M_COUNT || s_c.trace >= T_COUNT || s_c.view >= V_COUNT || !FREQ_OK(s_c.center))
		conf_default();
	if (s_c.band >= BAND_N)
		s_c.band = 0;
	{
		const InputFeature_t *in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
		s_in = in && in->size >= sizeof *in && in->claim(INPUT_BIT(KEY_HASH)) ? in : 0;
	}
	s_fn = s_frozen = false;
	s_ch_read = s_ch_n = 0;
	tone_reset();
	/* it opens on the radio's own frequency, the cursor on it, in its mode; the rest is as it was left */
	if (FREQ_OK(gVfo.freq)) {
		s_c.center = gVfo.freq;
		s_c.mode = gVfo.mod == MOD_AM ? M_AM : gVfo.mod == MOD_USB ? M_USB : gVfo.narrow ? M_NFM : M_FM;
	}
	fit_center();
	s_cur = N / 2u;
	if (gVfo.freq >= left_f() && gVfo.freq - left_f() < span_w())   /* near the radio's ends the band stops short */
		s_cur = (uint8_t)((gVfo.freq - left_f()) / step_w());
	s_listen = s_auto_live = s_typing = false;
	s_note_ms = 0;
	s_floor = -1;                        /* measured again: the first sweep sets it */
	traces_reset();
	for (unsigned r = 0; r < LIST_N; r++)
		B->list[r].f = 0;
	APP_HoldSaves(true);                 /* the VFO is the app's while it is open */
	RADIO_ProbeBegin();
	if (s_c.view == V_LEVEL)
		listen_on(freq_at(s_cur));
}

static void leave(void)
{
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);

	if (!B)
		return;
	if (s_typing)
		typing_end(false);
	if (s_in)
		s_in->release(INPUT_BIT(KEY_HASH));
	s_in = 0;
	tone_reset();
	if (!s_listen)
		RADIO_ProbeEnd();
	s_listen = s_auto_live = false;
	gVfo = s_vfo;                        /* the VFO as it was */
	RADIO_Apply();
	APP_HoldSaves(false);
	if (st && st->size >= 12u && st->save)
		st->save(CONF_KEY, &s_c, sizeof s_c);
}

static AppsResult_t tick(bool full)
{
	uint16_t ms = gAppTickMs;

	if (!B) {
		if (full) {
			ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, C_BG);
			UI_PrintString("NO SCRATCH RAM", 22, 52, C_TX, C_BG, 1);
			UI_PrintString("ANOTHER APP HAS IT", 10, 64, C_DIM, C_BG, 1);
		}
		return APPS_STAY;
	}
	if (full)
		draw_all();
	if (s_skip_ms)
		s_skip_ms = s_skip_ms > ms ? (uint16_t)(s_skip_ms - ms) : 0u;
	if (s_in) {                          /* F: pressed, it waits for the next key; pressed again, not */
		InputEdge_t e[4];
		uint8_t n = s_in->edges(e, 4);
		for (uint8_t i = 0; i < n; i++)
			if (e[i].contact == KEY_HASH && e[i].down && !s_typing) {
				s_fn = !s_fn;
				s_fn_ms = FN_MS;
				draw_bar();
			}
	}
	if (s_fn && (s_fn_ms = s_fn_ms > ms ? (uint16_t)(s_fn_ms - ms) : 0u) == 0u) {
		s_fn = false;
		draw_bar();
	}
	if (s_ch_read < CHANNEL_COUNT) {     /* the memory channels, for their ticks */
		Channel_t ch;
		for (unsigned k = 0; k < CH_A_TICK && s_ch_read < CHANNEL_COUNT; k++, s_ch_read++)
			if (CHANNEL_Load(s_ch_read, &ch) && ch.rx)
				B->chf[s_ch_n++] = ch.rx;
		if (s_ch_read >= CHANNEL_COUNT) {
			s_marks_dirty = true;
			if (s_c.view == V_PAN)
				draw_arrow();
		}
	}
	if (s_note_ms && (s_note_ms = s_note_ms > ms ? (uint16_t)(s_note_ms - ms) : 0u) == 0u)
		s_redraw_text = true;
	if (s_listen)
		listen_tick();
	else if (!s_frozen)
		sweep_tick();
	if (s_redraw_text) {
		s_redraw_text = false;
		draw_bar();
		draw_freq();
		draw_tags();
		if (s_c.view == V_PAN) {
			for (unsigned i = 0; i < N; i++)
				if (B->h[i] == 0xFF)
					draw_col(i);
			draw_arrow();
			if (s_wf_dirty)
				draw_waterfall();
		}
		draw_bottom();
	}
	if (s_listen && (s_draw_ms += ms) >= 100u) {   /* the level ten times a second while listening */
		s_draw_ms = 0;
		draw_bar();
		draw_tags();
		if (s_c.view == V_LEVEL)
			draw_level(false);
	}
	return APPS_STAY;
}

USER_APP_RX("SDR", enter, key, tick, leave,
	"UP/DN  CURSOR / TUNE\n"
	"4 6  PAN / FINE TUNE\n"
	"2 8  ZOOM IN / OUT\n"
	"5  CENTER ON CURSOR\n"
	"7 9  PREV/NEXT SIGNAL\n"
	"0  MODE\n"
	"1  TRACE\n"
	"3  AUTO LISTEN\n"
	"*  AUTO SQUELCH\n"
	"MENU  LISTEN\n"
	"V/M  SAVE CHANNEL\n"
	"A/B  PAN LIST LEVEL\n"
	"=  TYPE A FREQUENCY\n"
	"EXIT  LEAVE\n"
	"F UP/DN  SQUELCH\n"
	"F 1  HOLD / SWEEP\n"
	"F 3  SKIP / UNSKIP\n"
	"F 0  CLEAR SKIPS\n"
	"F 4 6  BANDS\n"
	"BLUE TICK: CHANNEL\n"
	"RED TICK: SKIPPED");
