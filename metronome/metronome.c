// METRONOME: 30 to 240 beats a minute, with a stress on the first of each bar. As on the PortaPack and the Flipper.
#include "app/userapp.h"

static uint16_t s_bpm;
static uint8_t  s_bar, s_beat;
static bool     s_run, s_redraw;
static uint32_t s_next;
static uint32_t s_tap;

static void enter(void)
{
	s_bpm = 120;
	s_bar = 4;
	s_redraw = true;
}
static void leave(void) { }

static void speed(int v) { s_bpm = (uint16_t)(v < 30 ? 30 : v > 240 ? 240 : v); }

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_MENU) {
		s_run = !s_run;
		s_beat = 0;
		s_next = gAppsUptimeMs;
	} else if (k == KEY_ACT_UP)
		speed(s_bpm + 1);
	else if (k == KEY_ACT_DOWN)
		speed(s_bpm - 1);
	else if (k == KEY_HASH)
		speed(s_bpm + 10);
	else if (k == KEY_STAR)
		speed(s_bpm - 10);
	else if (d == 0) {                                  // tapped twice: that speed
		uint32_t t = gAppsUptimeMs - s_tap;
		s_tap = gAppsUptimeMs;
		if (t >= 250 && t <= 2000)
			speed((int)((60000u + t / 2) / t));
	} else if (d > 0) {
		s_bar = (uint8_t)d;
		s_beat = 0;
	}
	s_redraw = true;
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	char b[22];

	if (full)
		Clear("METRONOME", "");
	if (s_run && (int32_t)(gAppsUptimeMs - s_next) >= 0) {
		RADIO_Beep(s_beat ? 1000 : 1800, 30);
		s_next += 60000u / s_bpm;
		s_redraw = true;
		s_beat = (uint8_t)((s_beat + 1) % s_bar);
	}
	if (full || s_redraw) {
		int on = (s_beat + s_bar - 1) % s_bar;
		s_redraw = false;
		Put(PutInt(b, s_bpm), "  ");
		UI_PrintString(b, 30, 26, COLOR_TEXT, COLOR_BG, 4);
		Print(5, "BEATS A MINUTE", COLOR_DIM);
		for (int i = 0; i < 9; i++)
			ST7735S_FillRect((uint8_t)(3 + 14 * i), 88, 10, 10, i >= s_bar ? COLOR_BG : s_run && i == on ? i ? COLOR_RX : COLOR_TX : COLOR_FAINT);
		Print(9, s_run ? "MENU STOP   0 TAP" : "MENU START  0 TAP", COLOR_DIM);
	}
	return APPS_STAY;
}

USER_APP("METRONOME", enter, key, tick, leave, "MENU  START/STOP\nUP  ONE FASTER\nDOWN  ONE SLOWER\n*  10 SLOWER\n#  10 FASTER\n1-9  BEATS A BAR\n0  TAP THE SPEED\nEXIT  LEAVE");
