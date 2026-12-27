#include "app/userapp.h"

/*
 * SEA BATTLE - 8x8 naval battle against a hunt-and-target AI.
 * Original code for Open-UV5R-Mini (128x128 colour display).
 * Static memory only, no dynamic allocation, tiny stack use.
 */

#define APP_VERSION "1.0"

#define N        8              /* board is N x N                      */
#define NSHIPS   5
#define GX       12             /* grid left edge (room for 1..8)      */
#define GY       24             /* grid top edge (room for A..H)       */
#define CS       11             /* cell pitch: 1 px line + 10 px cell  */
#define PX       104            /* side panel left edge                */
#define BAR_Y    114            /* status bar top                      */

#define C_OCEAN_R  RGB565(8, 22, 66)
#define C_OCEAN_F  RGB565(8, 36, 52)
#define C_GRID_R   RGB565(30, 58, 112)
#define C_GRID_F   RGB565(28, 66, 80)
#define C_MISS     RGB565(220, 228, 238)
#define C_HIT      RGB565(255, 110, 20)
#define C_HITX     RGB565(255, 240, 190)
#define C_SUNK     RGB565(112, 8, 28)
#define C_SUNKB    RGB565(255, 64, 72)
#define C_SUNKX    RGB565(255, 130, 130)
#define C_SHIP     RGB565(84, 126, 150)
#define C_SHIPI    RGB565(132, 186, 208)
#define C_REVEAL   RGB565(48, 112, 78)
#define C_REVEALI  RGB565(150, 214, 168)
#define C_CURSOR   RGB565(255, 230, 0)
#define C_GREEN    RGB565(90, 255, 120)
#define C_RED      RGB565(255, 80, 80)
#define C_CYAN     RGB565(90, 205, 235)
#define C_ORANGE   RGB565(255, 150, 40)
#define C_GRAY     RGB565(160, 170, 182)
#define C_BLACK    RGB565(0, 0, 0)

#define V_RADAR  0              /* enemy waters (you shoot here)       */
#define V_FLEET  1              /* your own fleet (AI shoots here)     */

#define P_PLAY   0              /* waiting for the player              */
#define P_AIWAIT 1              /* short pause, then the AI fires      */
#define P_AISHOW 2              /* showing the AI's shot on FLEET      */
#define P_OVER   3              /* game finished                       */

#define SH_NONE  0
#define SH_MISS  1
#define SH_HIT   2

typedef struct {
	uint8_t ship[N][N];         /* 0 = water, 1..5 = ship id           */
	uint8_t shot[N][N];         /* shots received on this board        */
	uint8_t left[NSHIPS + 1];   /* intact cells per ship id            */
	uint8_t afloat;             /* ships not yet sunk                  */
} Board;

static Board    s_bd[2];        /* [0] = your fleet, [1] = enemy fleet */
static const uint8_t s_len[NSHIPS] = { 4, 3, 3, 2, 2 };

static uint8_t  s_phase;
static uint8_t  s_view;
static uint8_t  s_cr, s_cc;     /* cursor row / column                 */
static int8_t   s_ai_last;      /* AI's latest shot (row*8+col) or -1  */
static bool     s_lost;
static uint8_t  s_wins, s_losses;
static uint32_t s_ai_at;
static uint32_t s_show_until;
static uint32_t s_rng = 2463534242u;

static char     s_msg[24];
static uint16_t s_msg_col;

static uint8_t  s_dirty[N];     /* per-row bit mask of cells to redraw */
static bool     s_full, s_f_bg, s_f_labels, s_f_panel, s_f_status, s_f_title;

/* ---------------------------------------------------------------- misc */

static uint32_t rnd32(void)
{
	s_rng ^= s_rng << 13;
	s_rng ^= s_rng >> 17;
	s_rng ^= s_rng << 5;
	return s_rng;
}

static int rnd(int n)
{
	return (int)((rnd32() >> 8) % (uint32_t)n);
}

static void stir(void)
{
	s_rng = s_rng * 1664525u + gAppsUptimeMs * 2654435761u + 1013904223u;
	if (s_rng == 0) s_rng = 2463534242u;
}

static char *cat(char *p, const char *s)
{
	while (*s) *p++ = *s++;
	*p = 0;
	return p;
}

static char *cell_name(char *p, int r, int c)
{
	*p++ = (char)('A' + c);
	*p++ = (char)('1' + r);
	*p = 0;
	return p;
}

static bool in_range(int r, int c)
{
	return r >= 0 && r < N && c >= 0 && c < N;
}

static bool is_sunk_cell(const Board *b, int r, int c)
{
	uint8_t id = b->ship[r][c];
	return id != 0 && b->shot[r][c] == SH_HIT && b->left[id] == 0;
}

static void mark_cell(int r, int c)
{
	s_dirty[r] |= (uint8_t)(1u << c);
}

static void mark_all(void)
{
	int r;
	for (r = 0; r < N; r++) s_dirty[r] = 0xFF;
	s_f_bg = true;
	s_f_labels = true;
	s_f_panel = true;
	s_f_status = true;
	s_f_title = true;
}

/* ------------------------------------------------------------ fleet setup */

static bool fits(const Board *b, int r, int c, int dr, int dc, int len, bool apart)
{
	int i;
	for (i = 0; i < len; i++) {
		int rr = r + i * dr;
		int cc = c + i * dc;
		if (!in_range(rr, cc) || b->ship[rr][cc] != 0) return false;
		if (apart) {
			if (in_range(rr - 1, cc) && b->ship[rr - 1][cc]) return false;
			if (in_range(rr + 1, cc) && b->ship[rr + 1][cc]) return false;
			if (in_range(rr, cc - 1) && b->ship[rr][cc - 1]) return false;
			if (in_range(rr, cc + 1) && b->ship[rr][cc + 1]) return false;
		}
	}
	return true;
}

static void put_ship(Board *b, int id, int r, int c, int dr, int dc)
{
	int i;
	for (i = 0; i < s_len[id - 1]; i++) b->ship[r + i * dr][c + i * dc] = (uint8_t)id;
}

static void place_fleet(Board *b)
{
	int i, r, c, t;

	for (r = 0; r < N; r++) {
		for (c = 0; c < N; c++) {
			b->ship[r][c] = 0;
			b->shot[r][c] = SH_NONE;
		}
	}
	b->afloat = NSHIPS;

	for (i = 0; i < NSHIPS; i++) {
		int id = i + 1;
		int len = s_len[i];
		bool done = false;

		b->left[id] = (uint8_t)len;

		/* random tries: first with a water gap between ships, then without */
		for (t = 0; t < 300 && !done; t++) {
			int dr = rnd(2);
			int dc = 1 - dr;
			r = rnd(N);
			c = rnd(N);
			if (fits(b, r, c, dr, dc, len, t < 150)) {
				put_ship(b, id, r, c, dr, dc);
				done = true;
			}
		}
		/* guaranteed fallback: first free spot found by scanning */
		for (r = 0; r < N && !done; r++) {
			for (c = 0; c < N && !done; c++) {
				if (fits(b, r, c, 0, 1, len, false)) {
					put_ship(b, id, r, c, 0, 1);
					done = true;
				} else if (fits(b, r, c, 1, 0, len, false)) {
					put_ship(b, id, r, c, 1, 0);
					done = true;
				}
			}
		}
	}
}

static void new_game(void)
{
	stir();
	place_fleet(&s_bd[0]);
	place_fleet(&s_bd[1]);
	s_phase = P_PLAY;
	s_view = V_RADAR;
	s_cr = 3;
	s_cc = 3;
	s_ai_last = -1;
	s_lost = false;
	s_msg[0] = 0;
	s_full = true;
	mark_all();
}

/* Fire at board idx. Returns 0 = miss, 1 = hit, 2 = sunk, -1 = already shot. */
static int shoot(int idx, int r, int c, int *sunk_len)
{
	Board *b = &s_bd[idx];
	uint8_t id = b->ship[r][c];

	if (b->shot[r][c] != SH_NONE) return -1;
	if (id == 0) {
		b->shot[r][c] = SH_MISS;
		return 0;
	}
	b->shot[r][c] = SH_HIT;
	b->left[id]--;
	if (b->left[id] == 0) {
		b->afloat--;
		*sunk_len = s_len[id - 1];
		return 2;
	}
	return 1;
}

/* -------------------------------------------------------------------- AI */

static bool unsunk_hit(const Board *b, int r, int c)
{
	return in_range(r, c) && b->shot[r][c] == SH_HIT && !is_sunk_cell(b, r, c);
}

static int ai_pick(void)
{
	static const int8_t dr[4] = { -1, 1, 0, 0 };
	static const int8_t dc[4] = { 0, 0, -1, 1 };
	const Board *b = &s_bd[0];
	uint8_t cand[N * N];
	int r, c, d, n, k, pass;

	for (k = 0; k < N * N; k++) cand[k] = 0;

	/* TARGET mode, pass 0: continue along a line of 2+ aligned hits.
	 * TARGET mode, pass 1: probe the orthogonal neighbours of any hit. */
	for (pass = 0; pass < 2; pass++) {
		n = 0;
		for (r = 0; r < N; r++) {
			for (c = 0; c < N; c++) {
				if (!unsunk_hit(b, r, c)) continue;
				for (d = 0; d < 4; d++) {
					int nr = r + dr[d];
					int nc = c + dc[d];
					if (pass == 0) {
						if (!unsunk_hit(b, r - dr[d], c - dc[d])) continue;
						while (unsunk_hit(b, nr, nc)) {
							nr += dr[d];
							nc += dc[d];
						}
					}
					if (in_range(nr, nc) && b->shot[nr][nc] == SH_NONE) {
						if (!cand[nr * N + nc]) n++;
						cand[nr * N + nc] = 1;
					}
				}
			}
		}
		if (n > 0) {
			k = rnd(n);
			for (r = 0; r < N * N; r++) {
				if (cand[r] && k-- == 0) return r;
			}
		}
	}

	/* HUNT mode: checkerboard parity, now and then any free cell */
	for (pass = 0; pass < 2; pass++) {
		n = 0;
		for (r = 0; r < N; r++) {
			for (c = 0; c < N; c++) {
				if (b->shot[r][c] != SH_NONE) continue;
				if (pass == 0 && ((r + c) & 1)) continue;
				n++;
			}
		}
		if (n == 0 || (pass == 0 && rnd(10) == 0)) continue;
		k = rnd(n);
		for (r = 0; r < N; r++) {
			for (c = 0; c < N; c++) {
				if (b->shot[r][c] != SH_NONE) continue;
				if (pass == 0 && ((r + c) & 1)) continue;
				if (k-- == 0) return r * N + c;
			}
		}
	}
	return 0; /* not reachable while a free cell exists */
}

/* ------------------------------------------------------------- game flow */

static void set_msg(const char *pre, int r, int c, const char *post, uint16_t col)
{
	char *p = cat(s_msg, pre);
	p = cell_name(p, r, c);
	cat(p, post);
	s_msg_col = col;
}

static void set_sunk_msg(const char *pre, int len, uint16_t col)
{
	char *p = cat(s_msg, pre);
	*p++ = (char)('0' + len);
	cat(p, "-SHIP!");
	s_msg_col = col;
}

static void set_view(uint8_t v)
{
	if (s_view != v) {
		s_view = v;
		mark_all();
	}
}

static void player_fire(void)
{
	int len = 0;
	int res = shoot(1, s_cr, s_cc, &len);

	if (res < 0) {
		RADIO_Beep(300, 40);
		cat(s_msg, "ALREADY SHOT");
		s_msg_col = COLOR_WARN;
		s_f_status = true;
		return;
	}
	mark_cell(s_cr, s_cc);
	s_f_panel = true;
	s_f_title = true;
	s_f_status = true;

	if (res == 2) {
		set_sunk_msg("YOU SUNK ", len, C_RED);
		RADIO_Beep(1500, 110);
	} else if (res == 1) {
		set_msg("YOU HIT ", s_cr, s_cc, "!", C_ORANGE);
		RADIO_Beep(1100, 50);
	} else {
		set_msg("YOU MISS ", s_cr, s_cc, "", C_GRAY);
		RADIO_Beep(450, 30);
	}

	if (s_bd[1].afloat == 0) {
		if (s_wins < 99) s_wins++;
		s_phase = P_OVER;
		s_msg[0] = 0;
		RADIO_Beep(1800, 220);
		mark_all();
		return;
	}
	s_phase = P_AIWAIT;
	s_ai_at = gAppsUptimeMs + 550;
}

static void ai_fire(void)
{
	int len = 0;
	int pick = ai_pick();
	int r = pick / N;
	int c = pick % N;
	int res = shoot(0, r, c, &len);

	s_ai_last = (int8_t)pick;
	if (res == 2) {
		set_sunk_msg("AI SUNK ", len, C_RED);
		RADIO_Beep(700, 110);
	} else if (res == 1) {
		set_msg("AI HIT ", r, c, "!", C_ORANGE);
		RADIO_Beep(800, 60);
	} else {
		set_msg("AI MISS ", r, c, "", C_GRAY);
		RADIO_Beep(400, 30);
	}

	s_lost = (s_bd[0].afloat == 0);
	if (s_lost && s_losses < 99) s_losses++;
	s_view = V_FLEET;
	s_phase = P_AISHOW;
	s_show_until = gAppsUptimeMs + (s_lost ? 1100 : 850);
	mark_all();
}

/* leave the AI-shot display; keep = stay on the FLEET view for inspection */
static void end_show(bool keep)
{
	if (s_lost) {
		s_phase = P_OVER;
		s_view = V_RADAR;
		s_msg[0] = 0;
		RADIO_Beep(250, 300);
	} else {
		s_phase = P_PLAY;
		s_view = keep ? V_FLEET : V_RADAR;
	}
	mark_all();
}

static void move_cursor(int dr, int dc)
{
	mark_cell(s_cr, s_cc);
	s_cr = (uint8_t)((s_cr + N + dr) % N);
	s_cc = (uint8_t)((s_cc + N + dc) % N);
	mark_cell(s_cr, s_cc);
	s_msg[0] = 0;
	s_f_labels = true;
	s_f_status = true;
}

/* ---------------------------------------------------------------- drawing */

static void frame(int x, int y, int w, int h, uint16_t col)
{
	ST7735S_FillRect((uint8_t)x, (uint8_t)y, (uint8_t)w, 1, col);
	ST7735S_FillRect((uint8_t)x, (uint8_t)(y + h - 1), (uint8_t)w, 1, col);
	ST7735S_FillRect((uint8_t)x, (uint8_t)(y + 1), 1, (uint8_t)(h - 2), col);
	ST7735S_FillRect((uint8_t)(x + w - 1), (uint8_t)(y + 1), 1, (uint8_t)(h - 2), col);
}

static void draw_x(int x, int y, uint16_t col)
{
	int i;
	for (i = 0; i < 5; i++) {
		ST7735S_FillRect((uint8_t)(x + i), (uint8_t)(y + i), 2, 1, col);
		ST7735S_FillRect((uint8_t)(x + 4 - i), (uint8_t)(y + i), 2, 1, col);
	}
}

static void draw_cell(int r, int c)
{
	bool radar = (s_view == V_RADAR);
	const Board *b = &s_bd[radar ? 1 : 0];
	int x = GX + c * CS + 1;
	int y = GY + r * CS + 1;
	uint8_t id = b->ship[r][c];
	uint8_t sh = b->shot[r][c];

	ST7735S_FillRect((uint8_t)x, (uint8_t)y, 10, 10, radar ? C_OCEAN_R : C_OCEAN_F);

	if (sh == SH_HIT) {
		if (is_sunk_cell(b, r, c)) {
			ST7735S_FillRect((uint8_t)x, (uint8_t)y, 10, 10, C_SUNKB);
			ST7735S_FillRect((uint8_t)(x + 1), (uint8_t)(y + 1), 8, 8, C_SUNK);
			draw_x(x + 2, y + 2, C_SUNKX);
		} else {
			ST7735S_FillRect((uint8_t)x, (uint8_t)y, 10, 10, C_HIT);
			draw_x(x + 2, y + 2, C_HITX);
		}
	} else if (sh == SH_MISS) {
		ST7735S_FillRect((uint8_t)(x + 4), (uint8_t)(y + 4), 2, 2, C_MISS);
	} else if (id != 0) {
		if (!radar) {
			ST7735S_FillRect((uint8_t)x, (uint8_t)y, 10, 10, C_SHIP);
			ST7735S_FillRect((uint8_t)(x + 2), (uint8_t)(y + 2), 6, 6, C_SHIPI);
		} else if (s_phase == P_OVER && s_lost) {
			ST7735S_FillRect((uint8_t)x, (uint8_t)y, 10, 10, C_REVEAL);
			ST7735S_FillRect((uint8_t)(x + 2), (uint8_t)(y + 2), 6, 6, C_REVEALI);
		}
	}

	if (radar) {
		if (s_phase != P_OVER && r == s_cr && c == s_cc) frame(x, y, 10, 10, C_CURSOR);
	} else if (s_ai_last == r * N + c) {
		frame(x, y, 10, 10, C_CURSOR);
	}
}

static void draw_labels(void)
{
	int i;
	bool show = (s_view == V_RADAR && s_phase != P_OVER);
	char s[2];

	s[1] = 0;
	ST7735S_FillRect(GX, 14, N * CS, 9, COLOR_BG);
	ST7735S_FillRect(0, GY, GX, N * CS, COLOR_BG);
	for (i = 0; i < N; i++) {
		s[0] = (char)('A' + i);
		UI_PrintString(s, (uint8_t)(GX + i * CS + 3), 15, (show && i == s_cc) ? C_CURSOR : COLOR_DIM, COLOR_BG, 1);
		s[0] = (char)('1' + i);
		UI_PrintString(s, 3, (uint8_t)(GY + i * CS + 2), (show && i == s_cr) ? C_CURSOR : COLOR_DIM, COLOR_BG, 1);
	}
}

static void draw_title(void)
{
	/* ships afloat, "mine v enemy". The title "SEA BATTLE" is drawn by Clear() from x = 12
	 * and ends at x = 72, so the counter sits in the gap between x = 72 and the battery
	 * area, which starts at x = 101 (UI_BAR_RIGHT_END = 99). */
	char a[2], b[2];
	a[0] = (char)('0' + s_bd[0].afloat);
	b[0] = (char)('0' + s_bd[1].afloat);
	a[1] = 0;
	b[1] = 0;
	ST7735S_FillRect(73, 1, 27, 9, COLOR_BAR);
	UI_PrintString(a, 77, 2, C_GREEN, COLOR_BAR, 1);
	UI_PrintString("v", 83, 2, COLOR_DIM, COLOR_BAR, 1);
	UI_PrintString(b, 89, 2, C_ORANGE, COLOR_BAR, 1);
}

static void draw_panel(void)
{
	int i, k;
	bool radar = (s_view == V_RADAR);
	const Board *b = &s_bd[radar ? 1 : 0];
	char num[4];

	ST7735S_FillRect(PX - 2, 14, 128 - PX + 2, BAR_Y - 14, COLOR_BG);
	UI_PrintString(radar ? "RDR" : "FLT", PX + 2, 15, radar ? C_ORANGE : C_CYAN, COLOR_BG, 1);

	for (i = 0; i < NSHIPS; i++) {
		int id = i + 1;
		int hits = s_len[i] - b->left[id];
		for (k = 0; k < s_len[i]; k++) {
			uint16_t col = C_SHIP;
			if (b->left[id] == 0) col = C_SUNKB;
			else if (!radar && k < hits) col = C_HIT;
			ST7735S_FillRect((uint8_t)(PX + 2 + k * 5), (uint8_t)(GY + 6 + i * 8), 4, 4, col);
		}
	}

	num[0] = 'W';
	num[1] = ':';
	if (s_wins >= 10) {
		num[2] = (char)('0' + s_wins / 10);
		num[3] = 0;
		UI_PrintString(num, PX, GY + 56, C_GREEN, COLOR_BG, 1);
		num[0] = (char)('0' + s_wins % 10);
		num[1] = 0;
		UI_PrintString(num, PX + 18, GY + 56, C_GREEN, COLOR_BG, 1);
	} else {
		num[2] = (char)('0' + s_wins);
		num[3] = 0;
		UI_PrintString(num, PX, GY + 56, C_GREEN, COLOR_BG, 1);
	}
	num[0] = 'L';
	num[1] = ':';
	if (s_losses >= 10) {
		num[2] = (char)('0' + s_losses / 10);
		num[3] = 0;
		UI_PrintString(num, PX, GY + 68, C_RED, COLOR_BG, 1);
		num[0] = (char)('0' + s_losses % 10);
		num[1] = 0;
		UI_PrintString(num, PX + 18, GY + 68, C_RED, COLOR_BG, 1);
	} else {
		num[2] = (char)('0' + s_losses);
		num[3] = 0;
		UI_PrintString(num, PX, GY + 68, C_RED, COLOR_BG, 1);
	}
}

static void print_centered(const char *s, uint16_t col)
{
	int n = 0;
	while (s[n]) n++;
	UI_PrintString(s, (uint8_t)((128 - 6 * n) / 2), BAR_Y + 4, col, COLOR_BG, 1);
}

static void draw_status(void)
{
	ST7735S_FillRect(0, BAR_Y, 128, 128 - BAR_Y, COLOR_BG);

	if (s_phase == P_OVER) {
		if (s_lost) print_centered("DEFEAT!  5/*=NEW", C_RED);
		else print_centered("VICTORY!  5/*=NEW", C_GREEN);
	} else if (s_msg[0]) {
		print_centered(s_msg, s_msg_col);
	} else if (s_phase == P_AIWAIT) {
		print_centered("AI FIRING...", C_ORANGE);
	} else if (s_view == V_FLEET) {
		print_centered("YOUR FLEET  0:RADAR", C_CYAN);
	} else {
		char nm[3];
		cell_name(nm, s_cr, s_cc);
		UI_PrintString(nm, 13, BAR_Y + 4, C_CURSOR, COLOR_BG, 1);
		UI_PrintString(" 5:FIRE 0:FLEET", 25, BAR_Y + 4, COLOR_DIM, COLOR_BG, 1);
	}
}

static void render(void)
{
	int r, c;

	if (s_full) {
		Clear("SEA BATTLE", "");
		s_full = false;
		mark_all();
	}
	if (s_f_bg) {
		ST7735S_FillRect(GX, GY, N * CS, N * CS, s_view == V_RADAR ? C_GRID_R : C_GRID_F);
		s_f_bg = false;
	}
	if (s_f_title) {
		draw_title();
		s_f_title = false;
	}
	if (s_f_labels) {
		draw_labels();
		s_f_labels = false;
	}
	for (r = 0; r < N; r++) {
		if (!s_dirty[r]) continue;
		for (c = 0; c < N; c++) {
			if (s_dirty[r] & (1u << c)) draw_cell(r, c);
		}
		s_dirty[r] = 0;
	}
	if (s_f_panel) {
		draw_panel();
		s_f_panel = false;
	}
	if (s_f_status) {
		draw_status();
		s_f_status = false;
	}
}

/* -------------------------------------------------------------- app hooks */

static void enter(void)
{
	s_wins = 0;
	s_losses = 0;
	s_rng ^= (uint32_t)Random(32768) * 40503u;
	new_game();
}

static void leave(void)
{
}

static AppsResult_t key(KEY_Code_t k)
{
	int d;

	if (k == KEY_ACT_EXIT) return APPS_EXIT;
	stir();

	if (k == KEY_STAR) {
		RADIO_Beep(1000, 40);
		new_game();
		return APPS_STAY;
	}

	d = KEY_Digit(k);
	bool fire = (d == 5 || k == KEY_ACT_MENU);
	bool toggle = (d == 0 || k == KEY_HASH);

	if (s_phase == P_AISHOW) {
		/* any key ends the AI-shot display; # keeps the FLEET view */
		end_show(toggle && !s_lost);
		if (toggle || fire) return APPS_STAY;
	}

	if (toggle) {
		set_view(s_view == V_RADAR ? V_FLEET : V_RADAR);
		s_f_status = true;
		RADIO_Beep(1100, 30);
		return APPS_STAY;
	}

	if (fire) {
		if (s_phase == P_OVER) new_game();
		else if (s_phase == P_AIWAIT) return APPS_STAY;
		else if (s_view == V_FLEET) {
			set_view(V_RADAR);
			s_f_status = true;
		} else {
			player_fire();
		}
		return APPS_STAY;
	}

	if (s_phase != P_PLAY) return APPS_STAY;

	if (d == 2 || d == 4 || d == 6 || d == 8 || k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (s_view == V_FLEET) {
			set_view(V_RADAR);
			s_f_status = true;
		} else if (d == 2 || k == KEY_ACT_UP) {
			move_cursor(-1, 0);
		} else if (d == 8 || k == KEY_ACT_DOWN) {
			move_cursor(1, 0);
		} else if (d == 4) {
			move_cursor(0, -1);
		} else {
			move_cursor(0, 1);
		}
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	uint32_t now = gAppsUptimeMs;

	if (s_phase == P_AIWAIT && (int32_t)(now - s_ai_at) >= 0) {
		ai_fire();
	} else if (s_phase == P_AISHOW && (int32_t)(now - s_show_until) >= 0) {
		end_show(false);
	}

	if (full) s_full = true;
	render();
	return APPS_STAY;
}

USER_APP("SEA BATTLE", enter, key, tick, leave,
         "2/8    CURSOR UP/DN\n"
         "4/6    CURSOR L/R\n"
         "5 MENU FIRE / NEW\n"
         "0      RADAR / FLEET\n"
         "*      NEW GAME\n"
         "EXIT   LEAVE");
