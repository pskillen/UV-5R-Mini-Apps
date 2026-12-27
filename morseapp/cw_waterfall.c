/* MORSE waterfall panel, adapted from the p5 WATERFALL app. It owns the receiver while open. */
#include "cw_waterfall.h"
#include "decoder.h"
#include "app/keys.h"
#include "driver/st7735s.h"
#include "radio/radio.h"
#include "ui/helper.h"
#include "ui/screen_main.h"
#include "ui/status.h"
#include "ui/theme.h"

#define COLS      64u
#define ROWS      40u                     /* keep the combined app within its 1536-byte RAM slot */
#define TOP       24u
#define SETTLE_US 3200u                  /* as the spectrum app */
#define PER_TICK  3u

#define s_map (cw_scratch.map)
_Static_assert(sizeof s_map == ROWS * (COLS / 2u), "waterfall map size");
/* REG_67 supplies 9 bits. Store the ninth bits as a separate bit plane.
 * No loss of precision or history, even if a sweep is interrupted. */
static uint8_t s_now[COLS], s_hi[COLS / 8u];
static uint16_t s_sum;       /* at most 64 * 511 */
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
	memset(s_map, 0, sizeof s_map);
	s_top = s_pos = 0;
}

static uint8_t sample_at(const uint8_t *row, int bin)
{
	if (bin < 0 || bin >= (int)COLS)
		return 0;
	return (uint8_t)(bin & 1 ? row[bin / 2] >> 4 : row[bin / 2] & 15u);
}

static void shift_history(int bins)
{
	s_pos = 0;                           /* a partial sweep used the previous centre */
	if (!bins)
		return;
	for (unsigned y = 0; y < ROWS; y++) {
		uint8_t shifted[COLS / 2u];
		for (unsigned x = 0; x < COLS / 2u; x++) {
			int old_bin = (int)(x * 2u) + bins;
			shifted[x] = (uint8_t)(sample_at(s_map[y], old_bin) | sample_at(s_map[y], old_bin + 1) << 4);
		}
		memcpy(s_map[y], shifted, sizeof shifted);
	}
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
	int avg = (int)(s_sum / COLS);
	s_top = (uint8_t)((s_top + ROWS - 1u) % ROWS);
	for (unsigned i = 0; i < COLS; i++) {
		int raw = s_now[i] | (((s_hi[i >> 3] >> (i & 7u)) & 1u) << 8);
		int v = (raw - avg + 4) / 4;        /* raw is 0.5 dB: 2 dB a colour */
		uint8_t *p = &s_map[s_top][i / 2u];
		v = v < 0 ? 0 : v > 15 ? 15 : v;
		*p = (uint8_t)(i & 1u ? (*p & 15u) | v << 4 : (*p & 0xF0u) | v);
	}
	paint();
}

void CW_WaterfallOpen(void)
{
	const Vfo_t *v = APP_Vfo();
	uint32_t half;

	s_step = v->step < RADIO_StepN() ? v->step : 4;
	half = RADIO_StepAt(s_step) * (COLS / 2u);
	s_centre = v->freq < FREQ_MIN + half ? FREQ_MIN + half :
	           v->freq > FREQ_MAX - half ? FREQ_MAX - half : v->freq;
	s_mark = COLS / 2u;
	restart();
	RADIO_ProbeBegin();
	frame();
}

void CW_WaterfallClose(void) { RADIO_ProbeEnd(); }

AppsResult_t CW_WaterfallKey(KEY_Code_t k)
{
	uint32_t old = s_centre, half = RADIO_StepAt(s_step) * (COLS / 2u);
	uint8_t old_step = s_step;

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_MENU) {
		uint32_t f = freq_at(s_mark);
		if (!FREQ_OK(f))
			return APPS_STAY;
		gAppsTune = f;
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
	if (s_step != old_step) {
		restart();
	} else if (s_centre != old) {
		int32_t step = RADIO_StepAt(s_step);
		int32_t delta = (int32_t)s_centre - (int32_t)old;
		/* Pans are whole bins. At a clamped band edge use the nearest bin. */
		shift_history((delta + (delta < 0 ? -step / 2 : step / 2)) / step);
	} else {
		return APPS_STAY;
	}
	labels();
	paint();
	return APPS_STAY;
}

void CW_WaterfallTick(bool full)
{
	if (full)
		frame();
	for (unsigned n = 0; n < PER_TICK; n++) {
		uint32_t f = freq_at(s_pos);
		uint16_t raw = FREQ_OK(f) ? RADIO_ProbeRssi(f, SETTLE_US) : 0;
		if (!s_pos)
			s_sum = 0;
		s_sum = (uint16_t)(s_sum + raw);
		s_now[s_pos] = (uint8_t)raw;
		uint8_t *hi = &s_hi[s_pos >> 3];
		/* Each completed row shifts all eight old bits out of every byte. */
		*hi = (uint8_t)((*hi >> 1) | ((raw >> 8) << 7));
		if (++s_pos >= COLS) {
			s_pos = 0;
			row();
		}
	}
}
