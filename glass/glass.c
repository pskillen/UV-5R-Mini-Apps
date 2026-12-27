// GLASS: hundreds of MHz on one screen, with the strongest signal of each part kept. After Looking Glass on the PortaPack. Receive only.
#include "app/userapp.h"

#define COLS 124
#define STEP 2500u               // 25 kHz, in 10 Hz
static const struct { uint32_t lo, hi; char name[9]; } BAND[] = {
	{  1800000u,  66000000u, "18-660" }, { 10800000u, 17400000u, "108-174" }, { 14400000u, 14800000u, "2M" },
	{ 22000000u, 22500000u, "1.25M" },   { 40000000u, 47000000u, "400-470" }, { 43000000u, 44000000u, "70CM" },
	{ 84000000u, 130000000u, "840-1300" },
};
#define BANDS ((int)(sizeof BAND / sizeof BAND[0]))
#define TOP 30
#define TALL 74

static uint8_t  s_band, s_peak[COLS], s_drawn[COLS];
static uint16_t s_off[COLS];     // where in its column the peak was, in steps
static uint16_t s_at, s_round;
static uint8_t  s_cursor;
static bool     s_redraw;

static uint32_t width(void) { return (BAND[s_band].hi - BAND[s_band].lo) / COLS; }
static uint32_t start(int c) { return BAND[s_band].lo + (uint32_t)c * width(); }
static uint16_t steps(void) { return (uint16_t)(width() / STEP + 1u); }
static uint32_t peak_freq(void)
{
	uint32_t f = (start(s_cursor) + STEP - 1u) / STEP * STEP + s_off[s_cursor] * STEP;

	return f > BAND[s_band].hi ? BAND[s_band].hi : f;
}

static void wipe(void)
{
	for (int i = 0; i < COLS; i++) {
		s_peak[i] = 0;
		s_drawn[i] = 255;                         // drawn again, empty
	}
	s_at = s_round = 0;
	s_redraw = true;
}

static void enter(void)
{
	RADIO_ProbeBegin();
	s_cursor = COLS / 2;
	wipe();
}

static void leave(void) { RADIO_ProbeEnd(); }

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (d >= 1 && d <= BANDS) {
		s_band = (uint8_t)(d - 1);
		wipe();
	} else if (k == KEY_HASH)
		wipe();
	else if (k == KEY_ACT_UP)
		s_cursor = (uint8_t)((s_cursor + 1) % COLS);
	else if (k == KEY_ACT_DOWN)
		s_cursor = (uint8_t)((s_cursor + COLS - 1) % COLS);
	else if (k == KEY_STAR) {                    // to the strongest one
		for (int i = 0; i < COLS; i++)
			if (s_peak[i] > s_peak[s_cursor])
				s_cursor = (uint8_t)i;
	} else if (k == KEY_ACT_MENU && s_peak[s_cursor]) {
		gAppsTune = peak_freq();
		return APPS_TUNE;
	}
	s_redraw = true;
	return APPS_STAY;
}

static void bar(int c)
{
	int h = ((int)s_peak[c] / 2 - 25) * TALL / 80;      // -135 to -55 dBm

	h = h < 0 ? 0 : h > TALL ? TALL : h;
	if (h < TALL)
		ST7735S_FillRect((uint8_t)(2 + c), TOP, 1, (uint8_t)(TALL - h), COLOR_BG);
	if (h)
		ST7735S_FillRect((uint8_t)(2 + c), (uint8_t)(TOP + TALL - h), 1, (uint8_t)h, h > 40 ? COLOR_RX : h > 22 ? COLOR_WARN : COLOR_ACCENT);
	s_drawn[c] = s_peak[c];
}

static AppsResult_t tick(bool full)
{
	char b[22], *o;

	for (int i = 0; i < 3; i++) {                 // three looks, about 10 ms
		uint32_t f = (start(s_at) + STEP - 1u) / STEP * STEP;
		uint16_t off = (uint16_t)((s_round * 37u + s_at * 11u) % steps());
		f += off * STEP;
		if (f <= BAND[s_band].hi) {
			unsigned v = RADIO_ProbeRssi(f, 2800);
			v = v > 255u ? 255u : v;
			if (v >= s_peak[s_at]) {
				s_peak[s_at] = (uint8_t)v;
				s_off[s_at] = off;
			}
		}
		if (++s_at == COLS) {
			s_at = 0;
			s_round++;
			s_redraw = true;
		}
	}
	if (full) {
		Clear("GLASS", "");
		UI_PrintString("1-7 BAND  * PEAK  # 0", 2, 118, COLOR_DIM, COLOR_BG, 1);
		for (int i = 0; i < COLS; i++)
			s_drawn[i] = 255;
	}
	for (int c = 0; c < COLS; c++)
		if (s_drawn[c] != s_peak[c] || full)
			bar(c);
	if (full || s_redraw) {
		s_redraw = false;
		UI_TitleRight(BAND[s_band].name, COLOR_INFO);
		o = APPS_FormatMhz(b, peak_freq());
		o = Put(o, "  ");
		o = PutInt(o, (int)s_peak[s_cursor] / 2 - 160);
		Put(o, " DBM");
		UI_PrintPadded(b, 2, 16, COLOR_TEXT, COLOR_BG, 21);
		ST7735S_FillRect(0, TOP + TALL + 2, LCD_WIDTH, 6, COLOR_BG);
		ST7735S_FillRect((uint8_t)(2 + s_cursor), TOP + TALL + 2, 1, 6, COLOR_TEXT);
	}
	return APPS_STAY;
}

USER_APP("GLASS", enter, key, tick, leave, "1-7  BAND\nUP/DN  CURSOR\n*  STRONGEST\nMENU  TUNE THERE\n#  START AGAIN\nEXIT  LEAVE");
