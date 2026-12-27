// BREAKOUT: break the bricks with a ball and a paddle. Calls keep coming through underneath.

/* Breakout, our own, after the Breakout in F4HWN's and fagci's UV-K5 games.
 *
 * The 21 x 19 game board: 5 rows of bricks at the top, a 4-cell paddle on the bottom row, one ball moving
 * diagonally. 4 / 6 (or UP / DOWN, which repeat when held) move the paddle; the ball bounces off the walls, the
 * bricks (each one scores) and the paddle (its ends send it outward). Missing it costs one of 3 balls; clearing the
 * wall brings a new one, faster. MENU starts again, EXIT goes back. Receive keeps working underneath. */
#include "app/userapp.h"

#define ROWS    5
#define TOP     2                        /* the first brick row */
#define PAD_W   4
#define PAD_Y   (UI_GAME_H - 1)

static uint32_t s_bricks[ROWS];          /* bit x: a brick at column x */
static int8_t   s_bx, s_by, s_dx, s_dy;
static int8_t   s_px;                    /* the paddle's left cell */
static uint16_t s_ms, s_every, s_score;
static uint8_t  s_lives;
static bool     s_over, s_played, s_wait;   /* s_wait: the ball sits on the paddle until a key */

static const uint16_t ROW_COLOR[ROWS] = { COLOR_TX, COLOR_WARN, COLOR_ACCENT, COLOR_RX, COLOR_TEXT };

static void score(void)
{
	char t[22], *p = t;
	p = APPS_PutInt(p, s_score);         /* "23 B3": the score and the balls left (the title bar has room for 6) */
	*p++ = ' '; *p++ = 'B';
	APPS_PutInt(p, s_lives);
	UI_GameScore(t);
}

static void paddle(uint16_t color)
{
	for (int i = 0; i < PAD_W; i++)
		UI_GameCell((uint8_t)(s_px + i), PAD_Y, color);
}

static void wall(void)
{
	for (int r = 0; r < ROWS; r++) {
		s_bricks[r] = (1u << UI_GAME_W) - 1u;
		for (int x = 0; x < UI_GAME_W; x++)
			UI_GameCell((uint8_t)x, (uint8_t)(TOP + r), ROW_COLOR[r]);
	}
}

static void serve(void)
{
	s_bx = (int8_t)(s_px + 1);
	s_by = PAD_Y - 1;
	s_dx = 1;
	s_dy = -1;
	s_wait = true;
	UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_ACCENT);
}

static void redraw(void)
{
	UI_GameFrame("BREAKOUT");
	for (int r = 0; r < ROWS; r++)
		for (int x = 0; x < UI_GAME_W; x++)
			if (s_bricks[r] >> x & 1u)
				UI_GameCell((uint8_t)x, (uint8_t)(TOP + r), ROW_COLOR[r]);
	paddle(COLOR_TEXT);
	if (!s_over)
		UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_ACCENT);
	if (s_over)
		UI_GameScore("OVER MENU:GO");
	else
		score();
}

static void start(void)
{
	UI_GameFrame("BREAKOUT");
	s_score = 0;
	s_lives = 3;
	s_every = 110;
	s_px = (UI_GAME_W - PAD_W) / 2;
	s_over = false;
	s_played = true;
	s_ms = 0;
	wall();
	paddle(COLOR_TEXT);
	serve();
	score();
}

static void move(int d)
{
	int nx = s_px + d;
	if (nx < 0 || nx + PAD_W > UI_GAME_W)
		return;
	paddle(COLOR_BG);
	s_px = (int8_t)nx;
	paddle(COLOR_TEXT);
	if (s_wait) {                        /* the ball rides on the paddle */
		UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_BG);
		s_bx = (int8_t)(s_px + 1);
		UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_ACCENT);
	}
}

static bool brick_at(int x, int y)
{
	int r = y - TOP;
	return x >= 0 && x < UI_GAME_W && r >= 0 && r < ROWS && (s_bricks[r] >> x & 1u);
}

static void hit(int x, int y)
{
	s_bricks[y - TOP] &= ~(1u << x);
	UI_GameCell((uint8_t)x, (uint8_t)y, COLOR_BG);
	s_score = (uint16_t)(s_score + (ROWS - (y - TOP)));
	score();
}

static void enter(void)
{
	s_over = true;
	s_played = false;
}

static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (s_over) {
		if (k == KEY_ACT_MENU)
			start();
		return APPS_STAY;
	}
	if (k == KEY_4 || k == KEY_ACT_UP)
		move(-1);
	else if (k == KEY_6 || k == KEY_ACT_DOWN)
		move(1);
	else if (k == KEY_5 || k == KEY_ACT_MENU)
		s_wait = false;
	if (k == KEY_4 || k == KEY_6 || k == KEY_ACT_UP || k == KEY_ACT_DOWN)
		s_wait = false;                  /* any move serves */
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	int nx, ny;

	if (full) {
		if (s_played)
			redraw();
		else
			start();
		return APPS_STAY;
	}
	if (s_over || s_wait || (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) < s_every)
		return APPS_STAY;
	s_ms = 0;
	nx = s_bx + s_dx;
	ny = s_by + s_dy;
	if (nx < 0 || nx >= UI_GAME_W) {     /* side walls */
		s_dx = (int8_t)-s_dx;
		nx = s_bx + s_dx;
	}
	if (ny < 0) {                        /* the top */
		s_dy = 1;
		ny = s_by + 1;
	}
	if (brick_at(s_bx, ny)) {            /* straight above or below */
		hit(s_bx, ny);
		s_dy = (int8_t)-s_dy;
		ny = s_by;
		nx = s_bx + s_dx;
		if (nx < 0 || nx >= UI_GAME_W)
			nx = s_bx;
	} else if (brick_at(nx, ny)) {       /* a corner */
		hit(nx, ny);
		s_dy = (int8_t)-s_dy;
		s_dx = (int8_t)-s_dx;
		nx = s_bx;
		ny = s_by;
	}
	if (ny == PAD_Y) {
		if (nx >= s_px - 1 && nx <= s_px + PAD_W) {   /* on the paddle (its corners too) */
			s_dy = -1;
			if (nx <= s_px)
				s_dx = -1;
			else if (nx >= s_px + PAD_W - 1)
				s_dx = 1;
			ny = s_by;
			if (ny == PAD_Y - 1 && (nx < 0 || nx >= UI_GAME_W))
				nx = s_bx;
		} else {                         /* missed */
			UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_BG);
			if (--s_lives == 0) {
				s_over = true;
				UI_GameScore("OVER MENU:GO");
				return APPS_STAY;
			}
			score();
			serve();
			return APPS_STAY;
		}
	}
	UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_BG);
	s_bx = (int8_t)nx;
	s_by = (int8_t)ny;
	UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_ACCENT);
	{
		bool any = false;
		for (int r = 0; r < ROWS; r++)
			any = any || s_bricks[r];
		if (!any) {                      /* cleared: a new wall, faster */
			if (s_every > 50)
				s_every = (uint16_t)(s_every - 15u);
			UI_GameCell((uint8_t)s_bx, (uint8_t)s_by, COLOR_BG);
			wall();
			serve();
		}
	}
	return APPS_STAY;
}

USER_APP("BREAKOUT", enter, key, tick, leave,
	"4 6  PADDLE\nUP/DN  PADDLE\n5  SERVE\nMENU  SERVE/AGAIN\nEXIT  LEAVE");
