// REFLEX: how fast are you? The screen turns green after a while; press a digit.

/* REFLEX: how fast are you? The screen turns green after a while; press a digit.
 * Too early counts as a miss. The main loop looks at the keys every 10 ms, so that is how fine it measures.
 *
 * Keys: MENU or a digit starts and stops, * clears, EXIT back. */
#include "app/userapp.h"

enum { READY, WAIT, NOW, SHOW, EARLY };

static uint8_t  s_state;
static uint32_t s_at, s_rand;            /* when it turns green */
static uint16_t s_last, s_best, s_n;
static uint32_t s_sum;

static void number(char *b, const char *name, uint32_t v)
{
	while (*name)
		*b++ = *name++;
	b = APPS_PutInt(b, (int)v);
	*b++ = ' ';
	*b++ = 'M';
	*b++ = 'S';
	*b = 0;
}

static void draw(bool full)
{
	uint16_t bg = s_state == NOW ? COLOR_RX : s_state == WAIT ? COLOR_FAINT : s_state == EARLY ? COLOR_TX : COLOR_BG;
	char b[24];

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("REFLEX", "");
		UI_PrintString("DIGIT GO  * CLEAR", 2, 118, COLOR_DIM, COLOR_BG, 1);
	}
	ST7735S_FillRect(0, 14, LCD_WIDTH, 62, bg);
	if (s_state == SHOW) {
		number(b, "", s_last);
		UI_PrintString(b, 22, 36, COLOR_TEXT, bg, 2);
	} else
		UI_PrintString(s_state == NOW ? "PRESS!" : s_state == WAIT ? "WAIT" : s_state == EARLY ? "EARLY!" : "READY",
		               s_state == WAIT ? 40 : 30, 36, s_state == NOW ? COLOR_BG : COLOR_TEXT, bg, 2);
	b[0] = 0;
	if (s_n)
		number(b, "BEST    ", s_best);
	UI_PrintPadded(b, 2, 84, COLOR_WARN, COLOR_BG, 21);
	if (s_n)
		number(b, "AVERAGE ", s_sum / s_n);
	UI_PrintPadded(b, 2, 96, COLOR_INFO, COLOR_BG, 21);
}

static void enter(void)
{
	s_rand ^= gAppsUptimeMs * 2654435761u + 1u;
	s_state = READY;
}

static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_STAR) {
		s_n = 0;
		s_sum = 0;
		s_state = READY;
	} else if (KEY_Digit(k) < 0 && k != KEY_ACT_MENU)
		return APPS_STAY;
	else if (s_state == WAIT)
		s_state = EARLY;
	else if (s_state == NOW) {
		s_last = (uint16_t)(gAppsUptimeMs - s_at);
		if (!s_n || s_last < s_best)
			s_best = s_last;
		s_n++;
		s_sum += s_last;
		s_state = SHOW;
	} else {
		s_rand = s_rand * 1103515245u + 12345u + gAppsUptimeMs;
		s_at = gAppsUptimeMs + 1200u + (s_rand >> 16) % 3000u;
		s_state = WAIT;
	}
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (s_state == WAIT && (int32_t)(gAppsUptimeMs - s_at) >= 0) {
		s_state = NOW;
		draw(false);
		s_at = gAppsUptimeMs;
	} else if (s_state == NOW && gAppsUptimeMs - s_at > 3000u) {
		s_state = READY;
		draw(false);
	}
	if (full)
		draw(true);
	return APPS_STAY;
}

USER_APP("REFLEX", enter, key, tick, leave,
	"PRESS A DIGIT\nWAIT FOR GREEN\nPRESS ONE AGAIN\nMENU  START A ROUND\n*  CLEAR\nEXIT  LEAVE");
