// MINES: find the ten mines in a field of 81 squares. A game, as many other firmwares have one.
#include "app/userapp.h"

#define W 9
#define N (W * W)
#define MINES 10
#define SQ 11
#define LEFT 14
#define TOP 15

enum { MINE = 16, OPEN = 32, FLAG = 64 };
static uint8_t  s_f[N];          // low four bits: mines around
static uint8_t  s_at, s_todo;
static bool     s_laid, s_over, s_won, s_redraw, s_all;
static uint32_t s_t0, s_time;

static void start(void)
{
	memset(s_f, 0, sizeof s_f);
	s_at = N / 2;
	s_todo = N - MINES;
	s_laid = s_over = s_won = false;
	s_time = 0;
	s_redraw = s_all = true;
}
static void enter(void) { start(); }
static void leave(void) { }

static bool beside(int a, int b)
{
	int dx = a % W - b % W, dy = a / W - b / W;

	return dx >= -1 && dx <= 1 && dy >= -1 && dy <= 1;
}

// after the first square is chosen, so that one and those beside it are free
static void lay(void)
{
	for (int left = MINES; left; ) {
		int i = Random(N);
		if ((s_f[i] & MINE) || beside(i, s_at))
			continue;
		s_f[i] |= MINE;
		left--;
		for (int k = 0; k < N; k++)
			if (k != i && beside(k, i))
				s_f[k]++;
	}
	s_laid = true;
	s_t0 = gAppsUptimeMs;
}

static void open_(int at)
{
	s_f[at] |= OPEN;
	if (s_f[at] & MINE) {
		s_over = true;
		RADIO_Beep(300, 300);
		return;
	}
	s_todo--;
	// squares with nothing around open the ones beside them, until none is left
	for (bool more = true; more; ) {
		more = false;
		for (int i = 0; i < N; i++)
			if (!(s_f[i] & (OPEN | MINE | FLAG)))
				for (int k = 0; k < N; k++)
					if ((s_f[k] & (OPEN | 15)) == OPEN && beside(i, k)) {
						s_f[i] |= OPEN;
						s_todo--;
						more = true;
						break;
					}
	}
	if (!s_todo) {
		s_over = s_won = true;
		RADIO_Beep(1500, 200);
	}
}

static AppsResult_t key(KEY_Code_t k)
{
	int x = s_at % W, y = s_at / W;

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	s_redraw = true;
	if (s_over) {
		if (k == KEY_ACT_MENU || k == KEY_5)
			start();
		return APPS_STAY;
	}
	if (k == KEY_2 || k == KEY_ACT_UP)
		y = (y + W - 1) % W;
	else if (k == KEY_8 || k == KEY_ACT_DOWN)
		y = (y + 1) % W;
	else if (k == KEY_4)
		x = (x + W - 1) % W;
	else if (k == KEY_6)
		x = (x + 1) % W;
	else if (k == KEY_5 || k == KEY_ACT_MENU) {
		if (!s_laid)
			lay();
		if (!(s_f[s_at] & (OPEN | FLAG)))
			open_(s_at);
	} else if ((k == KEY_0 || k == KEY_HASH || k == KEY_STAR) && !(s_f[s_at] & OPEN))
		s_f[s_at] ^= FLAG;
	s_at = (uint8_t)(y * W + x);
	return APPS_STAY;
}

static void square(int i)
{
	static const uint16_t INK[9] = { 0, COLOR_INFO, COLOR_RX, COLOR_WARN, COLOR_ACCENT, COLOR_TX, COLOR_TX, COLOR_TX, COLOR_TX };
	uint8_t f = s_f[i];
	uint8_t x = (uint8_t)(LEFT + i % W * SQ), y = (uint8_t)(TOP + i / W * SQ);
	uint16_t bg = f & OPEN ? f & MINE ? COLOR_TX : COLOR_BAR : COLOR_DIM;
	char b[2] = { 0, 0 };

	ST7735S_FillRect(x, y, SQ - 1, SQ - 1, i == s_at ? COLOR_TEXT : bg);
	if (i == s_at)
		ST7735S_FillRect((uint8_t)(x + 1), (uint8_t)(y + 1), SQ - 3, SQ - 3, bg);
	if (s_over && (f & MINE))
		b[0] = '*';
	else if (f & FLAG)
		b[0] = 'F';
	else if ((f & OPEN) && (f & 15))
		b[0] = (char)('0' + (f & 15));
	if (b[0])
		UI_PrintString(b, (uint8_t)(x + 3), (uint8_t)(y + 2), (f & OPEN) && !(f & MINE) ? INK[f & 15] : COLOR_BG, bg, 1);
}

static AppsResult_t tick(bool full)
{
	static uint8_t was[N], was_at;
	static bool was_over;
	char b[22], *o;
	uint32_t t = s_laid && !s_over ? (gAppsUptimeMs - s_t0) / 1000u : s_time;

	if (full)
		Clear("MINES", "");
	if (full || s_redraw) {
		s_redraw = false;
		for (int i = 0; i < N; i++)
			if (full || s_all || was[i] != s_f[i] || i == s_at || i == was_at || was_over != s_over) {
				was[i] = s_f[i];
				square(i);
			}
		was_at = s_at;
		was_over = s_over;
		s_all = false;
		UI_PrintPadded(!s_over ? "5 OPEN  0 FLAG" : s_won ? "WELL DONE  5 AGAIN" : "MINE  5 AGAIN", 2, 118, s_over ? COLOR_WARN : COLOR_DIM, COLOR_BG, 21);
	}
	if (full || t != s_time || !s_laid) {
		int flags = 0;
		static uint32_t shown = 1;
		s_time = t;
		for (int i = 0; i < N; i++)
			flags += s_f[i] / FLAG;
		if (full || shown != t) {
			shown = t;
			o = PutInt(b, MINES - flags);
			PutInt(Put(o, "  "), (int)t);
			UI_TitleRight(b, COLOR_INFO);
		}
	}
	return APPS_STAY;
}

USER_APP("MINES", enter, key, tick, leave, "2 4 6 8  MOVE\nUP/DN  MOVE\n5  OPEN\n0 # *  FLAG\nMENU  OPEN/AGAIN\nEXIT  LEAVE");
