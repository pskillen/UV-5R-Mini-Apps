// DODGE: things fall, stay out of their way. Green ones are worth five points.

/* DODGE, a small game of our own: things fall, stay out of their way. Green ones are
 * worth five points. It gets faster.
 *
 * 21 x 19 cells; each row of falling things is a bit mask. 4 / 6 (or DOWN / UP) move, MENU plays again, EXIT leaves.
 * Receive keeps working underneath. */
#include "app/userapp.h"

static uint32_t s_rock[UI_GAME_H], s_gem[UI_GAME_H];   /* bit x: something in that cell */
static uint32_t s_rand;
static uint16_t s_ms, s_every, s_score;
static uint8_t  s_x, s_gap;
static bool     s_over, s_played;

static uint32_t rnd(uint32_t n)
{
	s_rand = s_rand * 1103515245u + 12345u;
	return (s_rand >> 16) % n;
}

static uint16_t color_at(int x, int y)
{
	if (y == UI_GAME_H - 1 && x == s_x)
		return s_over ? COLOR_WARN : COLOR_ACCENT;
	return s_rock[y] >> x & 1u ? COLOR_TX : s_gem[y] >> x & 1u ? COLOR_RX : COLOR_BG;
}

static void score(void)
{
	char t[12], *p = t;

	for (const char *q = s_over ? "OVER " : ""; *q; )
		*p++ = *q++;
	APPS_PutInt(p, s_score);
	UI_GameScore(t);
}

static void redraw(void)
{
	UI_GameFrame("DODGE");
	for (int y = 0; y < UI_GAME_H; y++)
		for (int x = 0; x < UI_GAME_W; x++)
			if (color_at(x, y) != COLOR_BG)
				UI_GameCell((uint8_t)x, (uint8_t)y, color_at(x, y));
	score();
}

static void start(void)
{
	for (int y = 0; y < UI_GAME_H; y++)
		s_rock[y] = s_gem[y] = 0;
	s_x = UI_GAME_W / 2;
	s_ms = s_score = s_gap = 0;
	s_every = 150;
	s_over = false;
	s_played = true;
	redraw();
}

/* the bottom row against the player */
static void touch(void)
{
	uint32_t me = 1u << s_x;

	if (s_gem[UI_GAME_H - 1] & me) {
		s_gem[UI_GAME_H - 1] &= ~me;
		s_score = (uint16_t)(s_score + 5u);
	}
	if (s_rock[UI_GAME_H - 1] & me)
		s_over = true;
}

static void step(void)
{
	for (int y = UI_GAME_H - 1; y >= 0; y--) {
		uint32_t r = y ? s_rock[y - 1] : 0, g = y ? s_gem[y - 1] : 0, change;
		if (!y && ++s_gap >= 3u) {       /* a new row: one to three rocks, sometimes a gem */
			s_gap = 0;
			for (uint32_t n = 1u + rnd(s_score < 20u ? 2u : 3u); n; n--)
				r |= (1u + 2u * rnd(2)) << rnd(UI_GAME_W - 1);
			if (!rnd(4))
				g = 1u << rnd(UI_GAME_W) & ~r;
		}
		change = (s_rock[y] ^ r) | (s_gem[y] ^ g);
		s_rock[y] = r;
		s_gem[y] = g;
		if (y == UI_GAME_H - 1)
			touch();
		for (int x = 0; change; x++, change >>= 1)
			if (change & 1u)
				UI_GameCell((uint8_t)x, (uint8_t)y, color_at(x, y));
	}
	if (s_gap == 1u && !s_over) {
		s_score++;
		if (s_every > 60u)
			s_every = (uint16_t)(s_every - 2u);
	}
	UI_GameCell(s_x, UI_GAME_H - 1, color_at(s_x, UI_GAME_H - 1));
	score();
}

static void enter(void)
{
	s_rand ^= gAppsUptimeMs * 2654435761u + 1u;
	s_over = true;
	s_played = false;
}

static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	uint8_t old = s_x;

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (s_over) {
		if (k == KEY_ACT_MENU)
			start();
		return APPS_STAY;
	}
	if ((k == KEY_4 || k == KEY_ACT_DOWN) && s_x)
		s_x--;
	else if ((k == KEY_6 || k == KEY_ACT_UP) && s_x < UI_GAME_W - 1)
		s_x++;
	else
		return APPS_STAY;
	touch();
	UI_GameCell(old, UI_GAME_H - 1, color_at(old, UI_GAME_H - 1));
	UI_GameCell(s_x, UI_GAME_H - 1, color_at(s_x, UI_GAME_H - 1));
	score();
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full) {
		if (s_played)
			redraw();
		else
			start();
	} else if (!s_over && (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) >= s_every) {
		s_ms = 0;
		step();
	}
	return APPS_STAY;
}

USER_APP("DODGE", enter, key, tick, leave,
	"4 6  MOVE\nUP/DN  MOVE\nRED STAY AWAY\nGREEN 5 POINTS\nMENU  PLAY AGAIN\nEXIT  LEAVE");
