/* Open-UV5R-Mini: WATERFALL (ENABLE_APP_WATERFALL): the band around the VFO's frequency over time, the newest sweep on
 * top, the level as a colour. 64 frequencies one step apart, measured as the spectrum app does (RADIO_ProbeRssi, the
 * same wait), so short transmissions leave a mark that can be read later. The audio is off while it runs.
 *
 * Keys: 4 / 6 the marker, UP / DOWN the centre by a quarter of what is shown, * smaller and # larger steps, MENU tunes
 * the VFO to the marker, EXIT back. Receive only.
 *
 * Each level is 4 bits, from the sweep's own average up (LO_DB to HI_DB above it), so noise stays dark anywhere. */
#include "app/userapp.h"
#include "app/keys.h"
#include "driver/st7735s.h"
#include "radio/radio.h"
#include "ui/helper.h"
#include "ui/screen_main.h"
#include "ui/status.h"
#include "ui/theme.h"

#define COLS      64u
#define ROWS      42u
#define TOP       24u
#define SETTLE_US 3200u                  /* as the spectrum app */
#define PER_TICK  3u

static uint8_t  s_map[ROWS][COLS / 2u];  /* s_top is the newest row */
static uint16_t s_now[COLS];
static uint8_t  s_top, s_pos, s_step, s_mark;
static uint32_t s_centre;

static const uint16_t COLOR[16] = {
	RGB565(0, 0, 0), RGB565(0, 0, 40), RGB565(0, 0, 80), RGB565(0, 0, 120), RGB565(0, 20, 170), RGB565(0, 60, 200),
	RGB565(0, 110, 220), RGB565(0, 160, 200), RGB565(0, 200, 150), RGB565(0, 220, 80), RGB565(120, 230, 0),
	RGB565(200, 220, 0), RGB565(255, 190, 0), RGB565(255, 130, 0), RGB565(255, 60, 0), RGB565(255, 255, 255),
};

static uint32_t freq_at(unsigned i)
{
	return s_centre + i * RADIO_StepAt(s_step) - COLS / 2u * RADIO_StepAt(s_step);
}

static void paint(void)
{
	ST7735S_SetWindow(0, TOP, COLS * 2u, ROWS * 2u);
	for (unsigned y = 0; y < ROWS * 2u; y++) {
		const uint8_t *r = s_map[(s_top + y / 2u) % ROWS];
		for (unsigned x = 0; x < COLS; x++) {
			uint16_t c = COLOR[x & 1u ? r[x / 2u] >> 4 : r[x / 2u] & 15u];
			ST7735S_PushPixel(c);
			ST7735S_PushPixel(c);
		}
	}
	ST7735S_End();
}

static void labels(void)
{
	char b[24], *o;
	uint32_t f = freq_at(s_mark), st = RADIO_StepAt(s_step);

	UI_FormatFreq(b, f);
	UI_PrintPadded(b, 2, 13, COLOR_TEXT, COLOR_BG, 10);
	o = APPS_PutInt(b, (int)(st / 100u));
	if (st % 100u) {
		*o++ = '.';
		*o++ = (char)('0' + st / 10u % 10u);
		if (st % 10u)
			*o++ = (char)('0' + st % 10u);
	}
	*o++ = 'K';
	*o = 0;
	UI_PrintPadded(b, 86, 13, COLOR_DIM, COLOR_BG, 7);
	ST7735S_FillRect(0, TOP + ROWS * 2u, LCD_WIDTH, 4, COLOR_BG);
	ST7735S_FillRect((uint8_t)(s_mark * 2u), TOP + ROWS * 2u, 2, 4, COLOR_WARN);
}

static void restart(void)
{
	uint8_t *p = s_map[0];

	for (unsigned i = 0; i < sizeof s_map; i++)
		p[i] = 0;
	s_top = s_pos = 0;
}

static void frame(void)
{
	ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
	UI_TitleBar("WATERFALL", "");
	UI_PrintString("4 6 MARK   MENU TUNE", 2, 117, COLOR_DIM, COLOR_BG, 1);
	labels();
	paint();
}

static void row(void)
{
	uint32_t sum = 0;
	int avg;

	for (unsigned i = 0; i < COLS; i++)
		sum += s_now[i];
	avg = (int)(sum / COLS);
	s_top = (uint8_t)((s_top + ROWS - 1u) % ROWS);
	for (unsigned i = 0; i < COLS; i++) {
		int v = (s_now[i] - avg + 4) / 4;        /* raw is 0.5 dB: 2 dB a colour */
		uint8_t *p = &s_map[s_top][i / 2u];
		v = v < 0 ? 0 : v > 15 ? 15 : v;
		*p = (uint8_t)(i & 1u ? (*p & 15u) | v << 4 : (*p & 0xF0u) | v);
	}
	paint();
}

static void enter(void)
{
	if (!s_centre) {                     /* opened; not back after a call, with the rows so far */
		s_centre = gVfo.freq;
		s_step = gVfo.step < RADIO_StepN() ? gVfo.step : 4;
		s_mark = COLS / 2u;
		restart();
	}
	s_pos = 0;
	RADIO_ProbeBegin();
}

static void leave(void) { RADIO_ProbeEnd(); }

static AppsResult_t key(KEY_Code_t k)
{
	uint32_t old = s_centre, half = RADIO_StepAt(s_step) * (COLS / 2u);

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_MENU) {
		gAppsTune = freq_at(s_mark);
		return APPS_TUNE;
	}
	if (k == KEY_4 || k == KEY_6) {
		s_mark = (uint8_t)((s_mark + (k == KEY_6 ? 1u : COLS - 1u)) % COLS);
		labels();
		return APPS_STAY;
	}
	if (k == KEY_ACT_UP)
		s_centre += half / 2u;
	else if (k == KEY_ACT_DOWN)
		s_centre -= half / 2u;
	else if (k == KEY_STAR && s_step)
		s_step--;
	else if (k == KEY_HASH && s_step + 1u < RADIO_StepN())
		s_step++;
	else
		return APPS_STAY;
	half = RADIO_StepAt(s_step) * (COLS / 2u);
	if (s_centre < FREQ_MIN + half || s_centre + half > FREQ_MAX) {
		s_centre = old;
		if (old < FREQ_MIN + half)
			s_centre = FREQ_MIN + half;
		if (old + half > FREQ_MAX)
			s_centre = FREQ_MAX - half;
	}
	restart();
	labels();
	paint();
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full)
		frame();
	for (unsigned n = 0; n < PER_TICK; n++) {
		uint32_t f = freq_at(s_pos);
		s_now[s_pos] = f >= FREQ_MIN && f <= FREQ_MAX ? RADIO_ProbeRssi(f, SETTLE_US) : 0;
		if (++s_pos >= COLS) {
			s_pos = 0;
			row();
		}
	}
	return APPS_STAY;
}

USER_APP_FULL("WATERFALL", enter, key, tick, leave, false, false,
	"4 6  MARKER\nUP/DN  MOVE\n* #  STEP\nMENU  TUNE THERE\nEXIT  LEAVE", 0);
