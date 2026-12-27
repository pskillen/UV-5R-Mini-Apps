/* Open-UV5R-Mini: TIMER (ENABLE_APP_TIMER): a stopwatch and a countdown that can start again by itself (a reminder to
 * identify every ten minutes). Both go on while the app is closed: the system shows the running one in the battery's place and
 * beeps at zero (APP_TimerSet).
 *
 * Keys: = stopwatch or countdown, MENU start / stop, * back to the start; countdown: four digits MMSS, # start again at
 * zero or not. EXIT back. */
#include "app/userapp.h"
#include "app/app.h"
#include "app/keys.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/status.h"
#include "ui/theme.h"

#define APP_NEEDS "APP_TimerGet"                         // the clocks as the system has them (since 1.0.21)

typedef struct { uint32_t from, sum; bool on; } Watch_t;   /* running since `from`, `sum` ms before that */

static Watch_t  s_w[2];                  /* stopwatch, countdown */
static uint32_t s_total = 600000u;       /* the countdown's length, ms */
static bool     s_down, s_again, s_rang;
static uint8_t  s_n;
static uint16_t s_typed, s_ms;

static uint32_t passed(const Watch_t *w) { return w->sum + (w->on ? gAppsUptimeMs - w->from : 0u); }

static void two(char *b, uint32_t v)
{
	b[0] = (char)('0' + v / 10u % 10u);
	b[1] = (char)('0' + v % 10u);
}

static void draw(bool full)
{
	Watch_t *w = &s_w[s_down];
	uint32_t t = passed(w);
	char b[12];

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("TIMER", "");
		UI_PrintString("MENU START  * RESET", 2, 106, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("= MODE", 2, 117, COLOR_DIM, COLOR_BG, 1);
	}
	UI_PrintPadded(s_down ? "COUNTDOWN" : "STOPWATCH", 2, 18, COLOR_INFO, COLOR_BG, 21);
	if (s_down)                          /* the seconds left, rounded up */
		t = t >= s_total ? 0u : (s_total - t + 999u) / 1000u * 1000u;
	if (s_down && s_n) {
		for (int k = 0; k < 4; k++)
			b[k < 2 ? k : k + 1] = '_';
		for (int k = s_n - 1, v = s_typed; k >= 0; k--, v /= 10)
			b[k < 2 ? k : k + 1] = (char)('0' + v % 10);
		b[2] = ':';
		b[5] = ' ';
		b[6] = ' ';
		b[7] = 0;
	} else {
		two(b, t / 60000u % 100u);
		b[2] = ':';
		two(b + 3, t / 1000u % 60u);
		b[5] = s_down ? ' ' : '.';
		b[6] = s_down ? ' ' : (char)('0' + t / 100u % 10u);
		b[7] = 0;
	}
	UI_PrintString(b, 1, 44, s_n ? COLOR_WARN : s_down && s_rang && !s_again ? COLOR_TX : w->on ? COLOR_RX : COLOR_TEXT, COLOR_BG, 3);
	UI_PrintPadded(s_down && s_rang && !s_again ? "TIME IS UP" : w->on ? "RUNNING" : "STOPPED", 2, 76, COLOR_TEXT, COLOR_BG, 21);
	UI_PrintPadded(!s_down ? "" : s_again ? "# AGAIN AT ZERO: YES" : "# AGAIN AT ZERO: NO", 2, 90, COLOR_DIM, COLOR_BG, 21);
}

static void stop(Watch_t *w)
{
	w->sum = passed(w);
	w->on = false;
}

static void report(void)                 /* the system's copies (app/apps.h) */
{
	for (uint8_t i = 0; i < 2u; i++) {
		AppTimer_t t = { s_w[i].from, s_w[i].sum, s_total, s_w[i].on, s_again };
		APP_TimerSet(i, &t);
	}
}

static void enter(void)                  /* the clocks go on in the system while the app is closed: take them back */
{
	AppTimer_t t;

	s_n = 0;
	for (uint8_t i = 0; i < 2u; i++) {
		if (!APP_TimerGet(i, &t))
			continue;
		s_w[i].from = t.from;
		s_w[i].sum = t.sum;
		s_w[i].on = t.on;
		if (t.total)
			s_total = t.total;
		s_again = t.again;
	}
	s_rang = s_w[1].sum >= s_total;     /* it ended while the app was closed */
	s_down = s_w[1].on ? 1 : 0;
}
static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	Watch_t *w = &s_w[s_down];
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT) {
		if (!s_n)
			return APPS_EXIT;
		s_n = 0;
	} else if (k == KEY_EQUALS) {
		s_down = !s_down;
		s_n = 0;
	} else if (k == KEY_STAR) {
		w->sum = 0;
		w->on = s_rang = false;
		s_n = 0;
	} else if (k == KEY_HASH && s_down)
		s_again = !s_again;
	else if (k == KEY_ACT_MENU) {
		if (w->on)
			stop(w);
		else {
			if (s_down && s_rang)
				w->sum = 0;
			s_rang = false;
			w->from = gAppsUptimeMs;
			w->on = true;
		}
	} else if (d >= 0 && s_down) {
		s_typed = (uint16_t)(s_n ? s_typed * 10u + (unsigned)d : (unsigned)d);
		if (++s_n == 4u) {
			uint32_t t = s_typed / 100u * 60u + s_typed % 100u;
			if (t)
				s_total = t * 1000u;
			w->sum = 0;
			w->on = s_rang = false;
			s_n = 0;
		}
	}
	report();
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	Watch_t *c = &s_w[1];

	if (c->on && passed(c) >= s_total) {
		if (s_again) {
			uint32_t t = passed(c) % s_total;
			c->sum = 0;
			c->from = gAppsUptimeMs - t;
		} else {
			c->sum = s_total;
			c->on = false;
			s_rang = true;
		}
	}
	s_ms = (uint16_t)(s_ms + APP_TICK_MS);
	if (s_ms >= 100u || full) {
		s_ms = 0;
		draw(full);
	}
	return APPS_STAY;
}

USER_APP_FULL("TIMER", enter, key, tick, leave, false, true,
	"MENU  START/STOP\n*  RESET\n=  STOPWATCH OR TIMER\n0-9  MIN MIN SEC SEC\n#  AGAIN AT ZERO\nEXIT  LEAVE", 0);
