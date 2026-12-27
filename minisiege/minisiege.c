#include "app/userapp.h"

/*
 * MINI SIEGE - a small medieval real-time strategy game for the UV-5R Mini.
 * Blue (you, bottom left) against Red (AI, top right) on a 16x13 tile map.
 * Original code for Open-UV5R-Mini. Static memory only, integer math only.
 */

#define APP_VERSION "1.1"
#define APP_AUTHOR  "@DC7LR"

#define MW    16
#define MH    13
#define NT    (MW * MH)
#define MY    12                /* map top on screen                    */
#define HUD_Y 116
#define ARMY_CAP 18             /* combat units per side (queue included) */
#define VIL_CAP  5
#define MAXU  (2 * (ARMY_CAP + VIL_CAP))
#define MAXT  8
#define MAXA  6
#define TG_T  64                /* target codes: unit 0..MAXU-1, tower TG_T + n, castle TG_C */
#define TG_C  (TG_T + MAXT)
#define OVERTIME 7200u          /* steps: 12 minutes */
#define STEP_MS 100             /* one simulation step                  */

enum { T_GRASS, T_WATER, T_BRIDGE, T_HILL, T_TREE, T_MINE, T_CASTLE };
enum { U_VIL, U_SWD, U_KNT };
enum { F_TEU, F_BRI, F_VIK, F_BYZ };
enum { PH_MENU, PH_HELP, PH_GAME, PH_PAUSE, PH_OVER };
enum { FL_MINE, FL_C0, FL_C1, FL_R0, FL_R1 };

#define C_GRASS   RGB565(56, 128, 44)
#define C_GRASSD  RGB565(38, 98, 32)
#define C_GRASSL  RGB565(100, 166, 62)
#define C_WATER   RGB565(36, 92, 196)
#define C_WATERL  RGB565(120, 182, 242)
#define C_STONE   RGB565(158, 154, 142)
#define C_STONED  RGB565(92, 88, 82)
#define C_STONEL  RGB565(206, 202, 190)
#define C_ROCK    RGB565(124, 108, 94)
#define C_ROCKD   RGB565(74, 64, 56)
#define C_ROCKL   RGB565(176, 162, 142)
#define C_LEAF    RGB565(22, 88, 34)
#define C_LEAFL   RGB565(54, 140, 52)
#define C_TRUNK   RGB565(104, 68, 34)
#define C_GOLD    RGB565(255, 210, 40)
#define C_GOLDD   RGB565(186, 128, 20)
#define C_WHITE   RGB565(255, 255, 255)
#define C_BLUE    RGB565(60, 124, 255)
#define C_BLUED   RGB565(26, 56, 160)
#define C_RED     RGB565(236, 50, 40)
#define C_REDD    RGB565(130, 20, 20)
#define C_SKIN    RGB565(238, 190, 140)
#define C_HORSE   RGB565(132, 84, 44)
#define C_STEEL   RGB565(206, 210, 220)
#define C_CURSOR  RGB565(255, 240, 60)
#define C_HUD     RGB565(14, 18, 28)
#define C_BLACK   RGB565(0, 0, 0)
#define C_GREEN   RGB565(90, 255, 120)
#define C_ORANGE  RGB565(255, 150, 40)
#define C_GRAY    RGB565(150, 160, 172)
#define C_SEL     RGB565(40, 60, 110)

typedef struct { uint16_t x, y; uint8_t hp, k, st, cd; } Unit;   /* x, y in 1/4 px; k: 0x80 | side << 2 | type */
typedef struct { uint8_t t, k, hp, cd; } Tower;                   /* k: 0x80 | side                       */
typedef struct { uint8_t on, x, y, tx, ty; } Arrow;               /* map pixels                           */
typedef struct {
	uint16_t gold, chp, cmax;
	uint8_t fac, age2, nq, tt, ccd, rally, kills, lost;
	uint8_t q[4];
} Side;

static Unit     s_u[MAXU];
static Tower    s_tw[MAXT];
static Arrow    s_ar[MAXA];
static Side     s_sd[2];
static uint8_t  s_fld[5][NT / 4];           /* flow fields, 2 bits a tile   */
static uint8_t  s_fa[NT / 8], s_fb[NT / 8], s_vis[NT / 8];
static uint8_t  s_dirty[NT / 8];
static uint8_t  s_hfrom, s_ph, s_sel, s_map, s_fac, s_diff, s_page, s_psel, s_cur, s_win;
static uint8_t  s_full, s_fbar, s_fhud, s_fover, s_fmenu, s_spark;
static uint8_t  s_ai_att, s_ai_wave, s_ai_think, s_ai_size;
static uint32_t s_steps, s_mexp;
static uint16_t s_mcol;
static uint32_t s_next, s_rng = 2463534242u;
static char     s_msg[22];
static int16_t  s_cx0, s_cy0, s_cx1, s_cy1;    /* clip rectangle */
static uint8_t  s_tg;                           /* found target: unit, TG_T + tower, TG_C castle */

static const int8_t DX[4] = { 0, 1, 0, -1 };
static const int8_t DY[4] = { -1, 0, 1, 0 };

/* rows 0..6 (row 6: its left half); the rest mirrors them (180 degrees), so both sides are fair */
static const char s_maps[3][113] = {
	"TTT...T.....TTTT" "T..............T" "...............T" "...^......G....."
	"......T........." "..G.........^..." "...T...G........",
	"TT....T......TTT" "T........G.....T" "...............T" "..T.......G....."
	"...........T...." "ww...........www" "www=wwww........",
	"TTT..^^.....TTTT" "T.....^........T" "...............T" "..^.....G......."
	"......GG...^...." "...^^^^^^^^^...." "...^^^^^........",
};
static const char *const s_mapn[3] = { "VALLEY", "RIVER", "HILLS" };
static const char *const s_facn[4] = { "TEUTONS", "BRITONS", "VIKINGS", "BYZANTINES" };
static const char *const s_facd[4] = { "KNIGHTS+  CASTLE+", "TOWER RANGE+ ATK+", "FAST CHEAP SWORDS", "GOLD+  CHEAP TOWERS" };
static const char *const s_difn[3] = { "EASY", "NORMAL", "HARD" };

/* ------------------------------------------------------------ helpers */

static uint32_t rnd32(void)
{
	s_rng ^= s_rng << 13;
	s_rng ^= s_rng >> 17;
	s_rng ^= s_rng << 5;
	return s_rng;
}
static int rnd(int n) { return (int)((rnd32() >> 8) % (uint32_t)n); }

static char *cat(char *p, const char *s)
{
	while (*s) *p++ = *s++;
	*p = 0;
	return p;
}
static char *num(char *p, int v)
{
	char b[6];
	int n = 0;
	if (v < 0) v = 0;
	do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 5);
	while (n) *p++ = b[--n];
	*p = 0;
	return p;
}
static int slen(const char *s) { int n = 0; while (s[n]) n++; return n; }
static int iabs(int v) { return v < 0 ? -v : v; }
static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

static void T(const char *s, int x, int y, uint16_t c, uint16_t bg)
{
	UI_PrintString(s, (uint8_t)x, (uint8_t)y, c, bg, 1);
}
static void Tc(const char *s, int y, uint16_t c, uint16_t bg) { T(s, (128 - 6 * slen(s)) / 2, y, c, bg); }

static void FR(int x, int y, int w, int h, uint16_t c)
{
	ST7735S_FillRect((uint8_t)x, (uint8_t)y, (uint8_t)w, (uint8_t)h, c);
}
static void clip(int x0, int y0, int x1, int y1)
{
	s_cx0 = (int16_t)x0; s_cy0 = (int16_t)y0; s_cx1 = (int16_t)x1; s_cy1 = (int16_t)y1;
}
/* a rectangle, clipped */
static void R(int x, int y, int w, int h, uint16_t c)
{
	int x1 = x + w, y1 = y + h;
	if (x < s_cx0) x = s_cx0;
	if (y < s_cy0) y = s_cy0;
	if (x1 > s_cx1) x1 = s_cx1;
	if (y1 > s_cy1) y1 = s_cy1;
	if (x1 > x && y1 > y) FR(x, y, x1 - x, y1 - y, c);
}
static void frame(int x, int y, int w, int h, uint16_t c)
{
	R(x, y, w, 1, c);
	R(x, y + h - 1, w, 1, c);
	R(x, y + 1, 1, h - 2, c);
	R(x + w - 1, y + 1, 1, h - 2, c);
}

/* -------------------------------------------------------------- map */

static int castle_of(int c, int r)
{
	if (r >= 1 && r <= 2 && c >= 13 && c <= 14) return 1;
	if (r >= 10 && r <= 11 && c >= 1 && c <= 2) return 0;
	return -1;
}
static int tile_at(int c, int r)
{
	char ch;
	if (castle_of(c, r) >= 0) return T_CASTLE;
	if ((c == 12 && r == 2) || (c == 3 && r == 10)) return T_GRASS;     /* the castles' gates */
	if (r < 6 || (r == 6 && c < 8)) ch = s_maps[s_map][r * MW + c];
	else ch = s_maps[s_map][(12 - r) * MW + 15 - c];
	switch (ch) {
	case 'w': return T_WATER;
	case '=': return T_BRIDGE;
	case '^': return T_HILL;
	case 'T': return T_TREE;
	case 'G': return T_MINE;
	default:  return T_GRASS;
	}
}
static int tl(int t) { return tile_at(t % MW, t / MW); }
static bool passable(int t) { int k = tl(t); return k == T_GRASS || k == T_BRIDGE; }
static bool pass_q(int x, int y) { return x >= 0 && y >= 0 && x < MW * 32 && y < MH * 32 && passable((y >> 5) * MW + (x >> 5)); }

static int  bit(const uint8_t *b, int t) { return b[t >> 3] >> (t & 7) & 1; }
static void setb(uint8_t *b, int t) { b[t >> 3] = (uint8_t)(b[t >> 3] | 1u << (t & 7)); }
static int  fdir(int f, int t) { return s_fld[f][t >> 2] >> ((t & 3) * 2) & 3; }

static void mark(int t) { if (t >= 0 && t < NT) setb(s_dirty, t); }
static void mark_all(void) { memset(s_dirty, 0xFF, sizeof s_dirty); }
/* the tiles a sprite at map pixel px, py with half size r covers */
static void mark_px(int px, int py, int r)
{
	int c0 = (px - r) >> 3, c1 = (px + r) >> 3, r0 = (py - r) >> 3, r1 = (py + r) >> 3, c, rr;
	if (px - r < 0) c0 = 0;
	if (py - r < 0) r0 = 0;
	if (c1 >= MW) c1 = MW - 1;
	if (r1 >= MH) r1 = MH - 1;
	for (rr = r0; rr <= r1; rr++) for (c = c0; c <= c1; c++) mark(rr * MW + c);
}
static void mark_unit(const Unit *u) { mark_px(u->x >> 2, u->y >> 2, 3); }

/* flow field f towards the seed tiles (kind: FL_...) */
static void bfs(int f)
{
	int t, d, any;
	memset(s_vis, 0, sizeof s_vis);
	memset(s_fa, 0, sizeof s_fa);
	memset(s_fld[f], 0, sizeof s_fld[f]);
	for (t = 0; t < NT; t++) {
		int c = t % MW, r = t / MW, seed;
		if (f == FL_MINE) seed = tile_at(c, r) == T_MINE;
		else if (f == FL_C0 || f == FL_C1) seed = castle_of(c, r) == f - FL_C0;
		else seed = t == s_sd[f - FL_R0].rally;
		if (seed) { setb(s_vis, t); setb(s_fa, t); }
	}
	do {
		any = 0;
		memset(s_fb, 0, sizeof s_fb);
		for (t = 0; t < NT; t++) {
			if (!bit(s_fa, t)) continue;
			for (d = 0; d < 4; d++) {
				int nc = t % MW + DX[d], nr = t / MW + DY[d], n;
				if (nc < 0 || nr < 0 || nc >= MW || nr >= MH) continue;
				n = nr * MW + nc;
				if (bit(s_vis, n) || !passable(n)) continue;
				setb(s_vis, n);
				setb(s_fb, n);
				s_fld[f][n >> 2] = (uint8_t)((s_fld[f][n >> 2] & ~(3u << ((n & 3) * 2))) | (unsigned)((d + 2) & 3) << ((n & 3) * 2));
				any = 1;
			}
		}
		memcpy(s_fa, s_fb, sizeof s_fa);
	} while (any);
}

/* ------------------------------------------------------------ rules */

static int u_side(const Unit *u) { return u->k >> 2 & 1; }
static int u_type(const Unit *u) { return u->k & 3; }

static int cost(int s, int ty)
{
	if (ty == U_VIL) return 50;
	if (ty == U_SWD) return s_sd[s].fac == F_VIK ? 45 : 60;
	return 100;
}
static int maxhp(int s, int ty)
{
	if (ty == U_VIL) return 25;
	if (ty == U_SWD) return 60;
	return 100 + (s_sd[s].age2 ? 40 : 0) + (s_sd[s].fac == F_TEU ? 30 : 0);
}
static int atk(int s, int ty)
{
	if (ty == U_VIL) return 2;
	if (ty == U_SWD) return 6;
	return 10 + (s_sd[s].age2 ? 4 : 0) + (s_sd[s].fac == F_TEU ? 3 : 0);
}
static int speed(int s, int ty)
{
	if (ty == U_VIL) return 5;
	if (ty == U_SWD) return s_sd[s].fac == F_VIK ? 8 : 6;
	return 9;
}
static int train_time(int s, int ty)
{
	if (ty == U_VIL) return 30;
	if (ty == U_SWD) return s_sd[s].fac == F_VIK ? 30 : 40;
	return 55;
}
static int tw_cost(int s)  { return s_sd[s].fac == F_BYZ ? 60 : 80; }
static int tw_hp(int s)    { return 120 + (s_sd[s].age2 ? 40 : 0); }
static int tw_atk(int s)   { return 6 + (s_sd[s].age2 ? 3 : 0) + (s_sd[s].fac == F_BRI ? 3 : 0); }
static int tw_range(int s) { return s_sd[s].fac == F_BRI ? 34 : 24; }
static int carry(int s)
{
	int g = s_map == 2 ? 10 : 7;
	if (s == 1) g += s_diff == 0 ? -2 : s_diff == 2 ? 1 : -1;
	return g;
}
static int castle_cx(int s) { return s ? 112 : 16; }
static int castle_cy(int s) { return s ? 16 : 88; }
static int castle_tile(int s) { return s ? 1 * MW + 13 : 10 * MW + 1; }
static int jx(int i) { return ((i * 7) % 5 - 2) * 4; }
static int jy(int i) { return ((i * 3) % 5 - 2) * 4; }

static int count(int s, int ty, bool queued)
{
	int i, n = 0;
	for (i = 0; i < MAXU; i++) if (s_u[i].k && u_side(&s_u[i]) == s && (ty < 0 ? u_type(&s_u[i]) != U_VIL : u_type(&s_u[i]) == ty)) n++;
	if (queued) for (i = 0; i < s_sd[s].nq; i++) if (ty < 0 ? s_sd[s].q[i] != U_VIL : s_sd[s].q[i] == ty) n++;
	return n;
}
static int towers(int s)
{
	int i, n = 0;
	for (i = 0; i < MAXT; i++) if (s_tw[i].k && (s_tw[i].k & 1) == s) n++;
	return n;
}
static int tower_at(int t)
{
	int i;
	for (i = 0; i < MAXT; i++) if (s_tw[i].k && s_tw[i].t == t) return i;
	return -1;
}

static void msg(const char *s, uint16_t col)
{
	cat(s_msg, s);
	s_mcol = col;
	s_mexp = s_steps + 22;
	s_fhud = 1;
}
static void msg_need(int g)
{
	char b[12], *p = cat(b, "NEED ");
	p = num(p, g);
	cat(p, "G");
	msg(b, C_ORANGE);
	RADIO_Beep(300, 40);
}

static void spawn(int s, int ty)
{
	int i;
	for (i = 0; i < MAXU; i++) {
		Unit *u = &s_u[i];
		if (u->k) continue;
		u->x = (uint16_t)((s ? 12 : 3) * 32 + 16 + jx(i));
		u->y = (uint16_t)((s ? 2 : 10) * 32 + 16 + jy(i));
		u->hp = (uint8_t)maxhp(s, ty);
		u->k = (uint8_t)(0x80 | s << 2 | ty);
		u->st = 0;
		u->cd = 0;
		mark_unit(u);
		return;
	}
}

static int queue_unit(int s, int ty)    /* 0 ok, 1 gold, 2 cap, 3 queue full */
{
	Side *d = &s_sd[s];
	if (d->nq >= 4) return 3;
	if (ty == U_VIL ? count(s, U_VIL, true) >= VIL_CAP : count(s, -1, true) >= ARMY_CAP) return 2;
	if (d->gold < cost(s, ty)) return 1;
	d->gold = (uint16_t)(d->gold - cost(s, ty));
	if (!d->nq) d->tt = (uint8_t)train_time(s, ty);
	d->q[d->nq++] = (uint8_t)ty;
	return 0;
}

static bool own_half(int s, int t)
{
	int c = t % MW, r = t / MW;
	int d0 = iabs(2 * c - 3) + iabs(2 * r - 21), d1 = iabs(2 * c - 27) + iabs(2 * r - 3);
	return s ? d1 < d0 : d0 < d1;
}
static int build_tower(int s, int t)    /* 0 ok, 1 gold, 2 blocked, 3 enemy land, 4 max */
{
	int i;
	if (tl(t) != T_GRASS || tower_at(t) >= 0) return 2;
	if (t == 10 * MW + 3 || t == 2 * MW + 12) return 2;      /* keep the gates free */
	if (!own_half(s, t)) return 3;
	if (towers(s) >= 4) return 4;
	if (s_sd[s].gold < tw_cost(s)) return 1;
	for (i = 0; i < MAXT; i++) {
		if (s_tw[i].k) continue;
		s_sd[s].gold = (uint16_t)(s_sd[s].gold - tw_cost(s));
		s_tw[i].t = (uint8_t)t;
		s_tw[i].k = (uint8_t)(0x80 | s);
		s_tw[i].hp = (uint8_t)tw_hp(s);
		s_tw[i].cd = 5;
		mark(t);
		return 0;
	}
	return 4;
}

static void age_up(int s)
{
	int i;
	s_sd[s].age2 = 1;
	s_sd[s].gold = (uint16_t)(s_sd[s].gold - 200);
	for (i = 0; i < MAXT; i++) if (s_tw[i].k && (s_tw[i].k & 1) == s) { s_tw[i].hp = (uint8_t)imax(s_tw[i].hp, s_tw[i].hp + 50 > 200 ? 200 : s_tw[i].hp + 50); mark(s_tw[i].t); }
	for (i = 0; i < MAXU; i++) if (s_u[i].k && u_side(&s_u[i]) == s && u_type(&s_u[i]) == U_KNT) { s_u[i].hp = (uint8_t)(s_u[i].hp + 40); mark_unit(&s_u[i]); }
	s_fbar = 1;
}

static void set_rally(int s, int t)
{
	if (s_sd[s].rally == t) return;
	if (s == 0) mark(s_sd[0].rally);
	s_sd[s].rally = (uint8_t)t;
	if (s == 0) mark(t);
	bfs(FL_R0 + s);
}

/* ------------------------------------------------------------ combat */

static void arrow(int x, int y, int tx, int ty)
{
	int i;
	for (i = 0; i < MAXA; i++) {
		if (s_ar[i].on) continue;
		s_ar[i].on = 1;
		s_ar[i].x = (uint8_t)x; s_ar[i].y = (uint8_t)y;
		s_ar[i].tx = (uint8_t)tx; s_ar[i].ty = (uint8_t)ty;
		return;
	}
}

static void castle_marks(int s)
{
	int c = s ? 13 : 1, r = s ? 1 : 10;
	mark(r * MW + c); mark(r * MW + c + 1); mark((r + 1) * MW + c); mark((r + 1) * MW + c + 1);
}

static void hit(int code, int dmg, int by)
{
	int e = !by;
	if (code < TG_T) {
		Unit *u = &s_u[code];
		if (u->hp > dmg) { u->hp = (uint8_t)(u->hp - dmg); return; }
		mark_unit(u);
		u->k = 0;
		if (s_sd[by].kills < 255) s_sd[by].kills++;
		if (s_sd[e].lost < 255) s_sd[e].lost++;
		s_fhud = 1;
	} else if (code < TG_C) {
		Tower *w = &s_tw[code - TG_T];
		if (w->hp > dmg) { w->hp = (uint8_t)(w->hp - dmg); mark(w->t); return; }
		mark(w->t);
		w->k = 0;
		if (e == 0) msg("TOWER LOST!", C_RED);
		else msg("TOWER DESTROYED!", C_GREEN);
	} else {
		Side *d = &s_sd[e];
		int before = d->chp * 4 / d->cmax, after;
		d->chp = (uint16_t)(d->chp > dmg ? d->chp - dmg : 0);
		after = d->chp * 4 / d->cmax;
		if (after != before) castle_marks(e);
		s_fbar = 1;
		if (e == 0 && (s_steps & 31) == 0) msg("CASTLE UNDER ATTACK", C_RED);
	}
}

/* the nearest enemy of side s within rng px of px, py (Chebyshev); -1 none */
static int find_target(int s, int px, int py, int rng, bool units_only, int *tx, int *ty)
{
	int i, best = rng + 1, d;
	s_tg = 255;
	for (i = 0; i < MAXU; i++) {
		const Unit *u = &s_u[i];
		if (!u->k || u_side(u) == s) continue;
		d = imax(iabs((u->x >> 2) - px), iabs((u->y >> 2) - py));
		if (d < best) { best = d; s_tg = (uint8_t)i; *tx = u->x >> 2; *ty = u->y >> 2; }
	}
	if (!units_only) {
		for (i = 0; i < MAXT; i++) {
			const Tower *w = &s_tw[i];
			int wx = (w->t % MW) * 8 + 4, wy = (w->t / MW) * 8 + 4;
			if (!w->k || (w->k & 1) == s) continue;
			d = imax(iabs(wx - px), iabs(wy - py)) - 2;
			if (d < best) { best = d; s_tg = (uint8_t)(TG_T + i); *tx = wx; *ty = wy; }
		}
		d = imax(iabs(castle_cx(!s) - px), iabs(castle_cy(!s) - py)) - 8;
		if (d < best) { best = d; s_tg = TG_C; *tx = castle_cx(!s); *ty = castle_cy(!s); }
	}
	return s_tg == 255 ? -1 : (best < 0 ? 0 : best);
}

static bool mv(Unit *u, int tx, int ty, int sp)
{
	int dx = tx - u->x, dy = ty - u->y, nx, ny;
	if (dx > sp) dx = sp;
	if (dx < -sp) dx = -sp;
	if (dy > sp) dy = sp;
	if (dy < -sp) dy = -sp;
	if (!dx && !dy) return true;
	nx = u->x + dx; ny = u->y + dy;
	if (pass_q(nx, ny)) { u->x = (uint16_t)nx; u->y = (uint16_t)ny; }
	else if (dx && pass_q(nx, u->y)) u->x = (uint16_t)nx;
	else if (dy && pass_q(u->x, ny)) u->y = (uint16_t)ny;
	else return false;
	return true;
}

static void follow(Unit *u, int i, int f, int sp)
{
	int t = (u->y >> 5) * MW + (u->x >> 5), d = fdir(f, t);
	int c = t % MW + DX[d], r = t / MW + DY[d];
	if (!mv(u, c * 32 + 16 + jx(i), r * 32 + 16 + jy(i), sp)) mv(u, (t % MW) * 32 + 16, (t / MW) * 32 + 16, sp);
}

static bool next_to(int t, int kind, int s)
{
	int dc, dr, c = t % MW, r = t / MW;
	for (dr = -1; dr <= 1; dr++) for (dc = -1; dc <= 1; dc++) {
		int nc = c + dc, nr = r + dr;
		if (nc < 0 || nr < 0 || nc >= MW || nr >= MH) continue;
		if (kind == T_CASTLE ? castle_of(nc, nr) == s : tile_at(nc, nr) == kind) return true;
	}
	return false;
}

static void unit_step(int i)
{
	Unit *u = &s_u[i];
	int s = u_side(u), ty = u_type(u), sp = speed(s, ty), t = (u->y >> 5) * MW + (u->x >> 5);
	int ox = u->x >> 2, oy = u->y >> 2, ost = u->st, tx = 0, ty2 = 0, d;

	if (u->cd) u->cd--;
	if (ty == U_VIL) {
		if (u->st == 1) {
			if (!u->cd) u->st = 2;
		} else if (u->st == 0) {
			if (next_to(t, T_MINE, s)) { u->st = 1; u->cd = (uint8_t)(s_sd[s].fac == F_BYZ ? 25 : 30); }
			else follow(u, i, FL_MINE, sp);
		} else {
			if (next_to(t, T_CASTLE, s)) {
				int g = s_sd[s].gold + carry(s) + (s_sd[s].fac == F_BYZ ? 1 : 0);
				s_sd[s].gold = (uint16_t)(g > 9999 ? 9999 : g);
				u->st = 0;
				s_fbar = 1;
			} else follow(u, i, FL_C0 + s, sp);
		}
	} else {
		d = find_target(s, ox, oy, 26, false, &tx, &ty2);
		if (d >= 0) {
			if (d <= (s_tg == TG_C ? 7 : 6)) {
				if (!u->cd) {
					hit(s_tg, atk(s, ty) * (ty == U_KNT && s_tg >= TG_T ? (s_sd[s].age2 ? 3 : 2) : 1), s);
					u->cd = (uint8_t)(ty == U_KNT ? 12 : 10);
					u->st ^= 1;
				}
			} else if (!mv(u, tx * 4, ty2 * 4, sp)) follow(u, i, FL_R0 + s, sp);
		} else if (s == 1 && s_ai_att && !(u->st & 2)) {         /* AI reinforcements wait at the castle for the next wave */
			if (!next_to(t, T_CASTLE, 1)) follow(u, i, FL_C1, sp);
		} else if (t == s_sd[s].rally) {
			mv(u, (t % MW) * 32 + 16 + jx(i), (t / MW) * 32 + 16 + jy(i), sp);
		} else follow(u, i, FL_R0 + s, sp);
	}
	if ((u->x >> 2) != ox || (u->y >> 2) != oy || u->st != ost) {
		mark_px(ox, oy, 3);
		mark_unit(u);
	}
}

static void shoot(int s, int x, int y, int rng, int dmg, uint8_t *cd)
{
	int tx = 0, ty = 0;
	if (*cd) { (*cd)--; return; }
	if (find_target(s, x, y, rng, true, &tx, &ty) < 0) return;
	arrow(x, y - 3, tx, ty);
	hit(s_tg, dmg, s);
	*cd = 15;
}

/* --------------------------------------------------------------- AI */

static void ai(void)
{
	static const uint8_t think[3] = { 20, 10, 6 }, vcap[3] = { 3, 5, 5 }, tcap[3] = { 1, 2, 3 };
	static const uint16_t first[3] = { 2700, 1800, 1100 }, aget[3] = { 60000u, 2400, 1500 }, towt[3] = { 1500, 900, 450 };
	static const uint8_t wave0[3] = { 5, 6, 8 };
	static const uint8_t spots[7][2] = { { 11, 4 }, { 12, 4 }, { 10, 2 }, { 13, 4 }, { 11, 1 }, { 9, 3 }, { 12, 5 } };
	Side *a = &s_sd[1];
	int v, ar, i, nf = 0, dif = s_diff, rally = a->rally, home = 3 * MW + 11, tx = 0, ty = 0;

	if (++s_ai_think < think[dif]) return;
	s_ai_think = 0;
	v = count(1, U_VIL, true);
	ar = count(1, -1, false);
	for (i = 0; i < MAXU; i++) if (s_u[i].k && u_side(&s_u[i]) == 1 && u_type(&s_u[i]) != U_VIL && (s_u[i].st & 2)) nf++;

	if (!s_ai_att && ar >= imax(5, imin(wave0[dif] + 2 * s_ai_wave, 16)) && s_steps > first[dif]) {
		s_ai_att = 1;
		s_ai_size = (uint8_t)ar;
		for (i = 0; i < MAXU; i++) if (s_u[i].k && u_side(&s_u[i]) == 1 && u_type(&s_u[i]) != U_VIL) s_u[i].st |= 2;
		rally = castle_tile(0);
		msg("ENEMY ATTACKS!", C_RED);
		RADIO_Beep(600, 80);
	} else if (s_ai_att && nf * 3 <= s_ai_size) {
		for (i = 0; i < MAXU; i++) s_u[i].st = (uint8_t)(s_u[i].st & ~2);
		s_ai_att = 0;
		if (s_ai_wave < 6) s_ai_wave++;
	}
	if (!s_ai_att) {
		rally = home;
		if (find_target(1, castle_cx(1), castle_cy(1), 44, true, &tx, &ty) >= 0) rally = (ty >> 3) * MW + (tx >> 3);
	}
	set_rally(1, rally);

	if (v < vcap[dif] && a->gold >= 50 && a->nq < 2) queue_unit(1, U_VIL);
	else if (!a->age2 && s_steps > aget[dif] && a->gold >= 200) age_up(1);
	else if (towers(1) < tcap[dif] && s_steps > towt[dif] && a->gold >= tw_cost(1) + 30 && (a->age2 || s_steps < aget[dif])) {
		for (i = 0; i < 7; i++) if (build_tower(1, spots[i][1] * MW + spots[i][0]) != 2) break;
	} else if (a->nq < 2 && !(!a->age2 && s_steps > aget[dif] && ar >= 3)) {
		if (a->gold >= 100 && (a->age2 || rnd(3) == 0)) queue_unit(1, U_KNT);
		else if (a->gold >= cost(1, U_SWD) + (dif == 0 ? 30 : 0)) queue_unit(1, U_SWD);
	}
}

/* ------------------------------------------------------------- step */

static void sim_step(void)
{
	int i, s;
	s_steps++;
	for (s = 0; s < 2; s++) {
		Side *d = &s_sd[s];
		int tr = s == 1 && s_diff == 2 ? 2 : 1;
		if (s_steps % (s == 1 && s_diff == 0 ? 40 : 20) == 0 && d->gold < 9999) { d->gold = (uint16_t)(d->gold + tr); s_fbar = 1; }
		if (d->nq) {
			if (d->tt > 1) d->tt--;
			else {
				int ty = d->q[0];
				spawn(s, ty);
				d->nq--;
				for (i = 0; i < d->nq; i++) d->q[i] = d->q[i + 1];
				if (d->nq) d->tt = (uint8_t)train_time(s, d->q[0]);
				if (s == 0) msg(ty == U_VIL ? "VILLAGER READY" : ty == U_SWD ? "SWORDSMAN READY" : "KNIGHT BUILT", C_GREEN);
			}
			if (s == 0 && (s_steps & 3) == 0) s_fhud = 1;
		}
		shoot(s, castle_cx(s), castle_cy(s), 30, 6, &d->ccd);
	}
	for (i = 0; i < MAXU; i++) if (s_u[i].k) unit_step(i);
	for (i = 0; i < MAXT; i++) {
		Tower *w = &s_tw[i];
		int sd = w->k & 1;
		if (w->k) shoot(sd, (w->t % MW) * 8 + 4, (w->t / MW) * 8 + 4, tw_range(sd), tw_atk(sd), &w->cd);
	}
	for (i = 0; i < MAXA; i++) {
		Arrow *a = &s_ar[i];
		int dx, dy;
		if (!a->on) continue;
		mark_px(a->x, a->y, 1);
		dx = a->tx - a->x; dy = a->ty - a->y;
		if (iabs(dx) <= 7 && iabs(dy) <= 7) { a->on = 0; continue; }
		a->x = (uint8_t)(a->x + (dx > 7 ? 7 : dx < -7 ? -7 : dx));
		a->y = (uint8_t)(a->y + (dy > 7 ? 7 : dy < -7 ? -7 : dy));
		mark_px(a->x, a->y, 1);
	}
	ai();
	if (s_steps >= OVERTIME && s_steps % 5 == 0) {          /* overtime: both castles crumble, the weaker one falls */
		for (s = 0; s < 2; s++) s_sd[s].chp = (uint16_t)(s_sd[s].chp > 2 ? s_sd[s].chp - 2 : 0);
		s_fbar = 1;
		if (s_steps == OVERTIME) { msg("OVERTIME!", C_RED); RADIO_Beep(500, 150); }
	}
	if (s_steps % 6 == 0) {
		s_spark ^= 1;
		for (i = 0; i < NT; i++) if (tl(i) == T_MINE) mark(i);
	}
	if (s_msg[0] && s_steps >= s_mexp) { s_msg[0] = 0; s_fhud = 1; }
	if (!s_sd[0].chp || !s_sd[1].chp) {
		s_win = s_sd[1].chp == 0;
		s_ph = PH_OVER;
		s_fover = 1;
		RADIO_Beep(s_win ? 1800 : 300, 250);
	}
}

static void new_match(void)
{
	int s;
	memset(s_u, 0, sizeof s_u);
	memset(s_tw, 0, sizeof s_tw);
	memset(s_ar, 0, sizeof s_ar);
	memset(s_sd, 0, sizeof s_sd);
	s_rng ^= gAppsUptimeMs * 2654435761u;
	if (!s_rng) s_rng = 2463534242u;
	for (s = 0; s < 2; s++) {
		Side *d = &s_sd[s];
		d->fac = (uint8_t)(s ? rnd(4) : s_fac);
		d->cmax = d->chp = (uint16_t)(d->fac == F_TEU ? 1600 : 1200);
		d->gold = 150;
		d->rally = (uint8_t)(s ? 3 * MW + 11 : 9 * MW + 4);
		bfs(FL_C0 + s);
		bfs(FL_R0 + s);
		spawn(s, U_VIL);
		spawn(s, U_VIL);
	}
	bfs(FL_MINE);
	s_cur = 9 * MW + 4;
	s_steps = 0;
	s_ai_att = s_ai_wave = s_ai_think = s_ai_size = 0;
	s_msg[0] = 0;
	msg("DEFEND YOUR CASTLE!", C_GOLD);
	s_ph = PH_GAME;
	s_full = 1;
	s_next = gAppsUptimeMs + STEP_MS;
}

/* ---------------------------------------------------------- drawing */

static void draw_castle(int s, int x, int y)
{
	uint16_t tc = s ? C_RED : C_BLUE, td = s ? C_REDD : C_BLUED;
	int q = s_sd[s].cmax ? s_sd[s].chp * 4 / s_sd[s].cmax : 4, i;
	R(x + 1, y + 6, 14, 10, C_STONE);
	for (i = 0; i < 4; i++) R(x + 1 + i * 4, y + 4, 2, 2, C_STONE);
	R(x + 5, y + 2, 6, 6, C_STONEL);
	R(x + 5, y + 1, 2, 1, C_STONEL);
	R(x + 9, y + 1, 2, 1, C_STONEL);
	R(x + 7, y, 1, 3, C_STONED);
	R(x + 8, y, 4, 2, tc);
	R(x + 1, y + 9, 14, 2, tc);
	R(x + 1, y + 15, 14, 1, C_STONED);
	R(x + 6, y + 11, 4, 5, C_TRUNK);
	R(x + 7, y + 11, 2, 1, td);
	R(x + 7, y + 4, 2, 2, C_BLACK);
	R(x + 2, y + 12, 2, 2, C_STONED);
	R(x + 12, y + 12, 2, 2, C_STONED);
	if (q < 2) { R(x + 3, y + 7, 1, 3, C_BLACK); R(x + 4, y + 8, 1, 2, C_BLACK); R(x + 12, y + 6, 2, 1, C_ROCKD); }
	if (q < 1) { R(x + 10, y + 12, 1, 3, C_BLACK); R(x + 2, y + 5, 3, 1, C_ORANGE); R(x + 11, y + 3, 2, 1, C_ORANGE); }
}

static void draw_tower(const Tower *w, int x, int y)
{
	int s = w->k & 1, mx = tw_hp(s);
	uint16_t tc = s ? C_RED : C_BLUE;
	R(x + 2, y + 3, 4, 5, C_STONE);
	R(x + 1, y + 1, 6, 2, C_STONEL);
	R(x + 2, y + 1, 1, 1, C_STONED);
	R(x + 5, y + 1, 1, 1, C_STONED);
	R(x + 2, y + 4, 4, 1, tc);
	R(x + 3, y + 5, 2, 2, C_BLACK);
	R(x + 2, y + 7, 4, 1, C_STONED);
	if (s_sd[s].age2) R(x + 3, y, 2, 1, C_GOLD);
	if (w->hp < mx) {
		R(x + 1, y, 6, 1, C_BLACK);
		R(x + 1, y, w->hp * 6 / mx + 1, 1, w->hp * 2 < mx ? C_RED : C_GREEN);
	}
}

static void draw_unit(const Unit *u, int i)
{
	int s = u_side(u), ty = u_type(u), x = (u->x >> 2), y = (u->y >> 2) + MY;
	uint16_t tc = s ? C_RED : C_BLUE, td = s ? C_REDD : C_BLUED;
	(void)i;
	if (ty == U_VIL) {
		R(x - 1, y - 3, 2, 2, C_SKIN);
		R(x - 1, y - 1, 3, 3, tc);
		R(x - 1, y + 2, 1, 1, C_BLACK);
		R(x + 1, y + 2, 1, 1, C_BLACK);
		if (u->st == 2) R(x + 2, y - 1, 2, 2, C_GOLD);
		if (u->st == 1) { R(x - 3, y - 3, 1, 4, C_TRUNK); R(x - 3, y - 3, 2, 1, C_STEEL); }
	} else if (ty == U_SWD) {
		R(x - 1, y - 3, 3, 1, C_STEEL);
		R(x - 1, y - 2, 3, 1, C_SKIN);
		R(x - 1, y - 1, 3, 3, tc);
		R(x - 3, y - 1, 2, 3, td);
		R(x + 2, y - (u->st & 1 ? 1 : 3), 1, 3, C_WHITE);
		R(x - 1, y + 2, 1, 1, C_BLACK);
		R(x + 1, y + 2, 1, 1, C_BLACK);
	} else {
		R(x - 3, y, 6, 2, C_HORSE);
		R(x + 2, y - 2, 2, 2, C_HORSE);
		R(x - 3, y + 2, 1, 1, C_BLACK);
		R(x + 1, y + 2, 1, 1, C_BLACK);
		R(x - 1, y - 2, 2, 2, tc);
		R(x - 1, y - 3, 2, 1, C_STEEL);
		R(x - 3, y - 1, 2, 1, td);
		R(x + 1, y - 3 + (u->st & 1), 1, 3, C_STEEL);
		if (s_sd[s].age2) R(x - 2, y - 3, 1, 1, C_GOLD);
	}
}

static void draw_tile(int t)
{
	int c = t % MW, r = t / MW, x = c * 8, y = r * 8 + MY, k = tile_at(c, r), i;
	unsigned h = (unsigned)t * 73u + 11u;
	clip(x, y, x + 8, y + 8);
	R(x, y, 8, 8, k == T_WATER || k == T_BRIDGE ? C_WATER : C_GRASS);
	switch (k) {
	case T_GRASS:
		R(x + (int)(h & 7), y + (int)(h >> 3 & 7), 1, 1, C_GRASSD);
		R(x + (int)(h >> 6 & 7), y + (int)(h >> 2 & 7), 1, 1, C_GRASSL);
		if (h & 0x100) R(x + (int)(h >> 4 & 7), y + (int)(h >> 7 & 7), 2, 1, C_GRASSD);
		break;
	case T_WATER:
		R(x + 1 + (r & 1) * 3, y + 2, 3, 1, C_WATERL);
		R(x + 4 - (r & 1) * 3, y + 5, 2, 1, C_WATERL);
		break;
	case T_BRIDGE:
		R(x + 1, y, 6, 8, C_STONE);
		R(x + 1, y, 1, 8, C_STONED);
		R(x + 6, y, 1, 8, C_STONED);
		R(x + 2, y + 2, 4, 1, C_STONEL);
		R(x + 2, y + 5, 4, 1, C_STONEL);
		break;
	case T_HILL:
		R(x + 1, y + 2, 6, 6, C_ROCK);
		R(x + 2, y + 1, 4, 1, C_ROCK);
		R(x + 3, y, 2, 1, C_ROCKL);
		R(x + 2, y + 2, 2, 2, C_ROCKL);
		R(x + 5, y + 5, 2, 2, C_ROCKD);
		R(x + 1, y + 7, 6, 1, C_ROCKD);
		break;
	case T_TREE:
		R(x + 3, y + 5, 2, 3, C_TRUNK);
		R(x + 1, y + 1, 6, 4, C_LEAF);
		R(x + 2, y, 4, 1, C_LEAF);
		R(x + 2, y + 1, 2, 2, C_LEAFL);
		break;
	case T_MINE:
		R(x + 1, y + 2, 6, 6, C_ROCK);
		R(x + 2, y + 1, 4, 1, C_ROCK);
		R(x + 1, y + 7, 6, 1, C_ROCKD);
		R(x + 2, y + 3, 2, 2, C_GOLD);
		R(x + 4, y + 5, 2, 2, C_GOLD);
		R(x + 5, y + 2, 1, 1, C_GOLDD);
		if (s_spark) { R(x + 5, y, 1, 3, C_WHITE); R(x + 4, y + 1, 3, 1, C_WHITE); }
		else R(x + 2, y + 3, 1, 1, C_WHITE);
		break;
	case T_CASTLE:
		i = castle_of(c, r);
		draw_castle(i, i ? 13 * 8 : 8, (i ? 1 : 10) * 8 + MY);
		break;
	}
	i = tower_at(t);
	if (i >= 0) draw_tower(&s_tw[i], x, y);
	if (t == s_sd[0].rally) {
		R(x + 2, y + 1, 1, 7, C_TRUNK);
		R(x + 3, y + 1, 4, 3, C_GOLD);
		R(x + 3, y + 2, 2, 1, C_BLUE);
	}
	for (i = 0; i < MAXU; i++) {
		const Unit *u = &s_u[i];
		int px = u->x >> 2, py = (u->y >> 2) + MY;
		if (u->k && px + 3 >= x && px - 3 < x + 8 && py + 3 >= y && py - 3 < y + 8) draw_unit(u, i);
	}
	for (i = 0; i < MAXA; i++) if (s_ar[i].on) { R(s_ar[i].x - 1, s_ar[i].y + MY - 1, 2, 2, C_WHITE); R(s_ar[i].x, s_ar[i].y + MY, 1, 1, C_GOLD); }
	if (t == s_cur && s_ph == PH_GAME) frame(x, y, 8, 8, C_CURSOR);
	clip(0, 0, 128, 128);
}

static void hpbar(int x, int s)
{
	int w = s_sd[s].chp * 19 / s_sd[s].cmax;
	clip(0, 0, 128, 128);
	frame(x, 2, 21, 7, C_GRAY);
	R(x + 1, 3, 19, 5, C_BLACK);
	R(x + 1, 3, w, 5, s ? C_RED : C_BLUE);
}

static void draw_bar(void)
{
	char b[8];
	FR(0, 0, 99, 11, COLOR_BAR);
	FR(2, 3, 5, 5, C_GOLD);
	FR(3, 4, 2, 2, C_GOLDD);
	num(b, s_sd[0].gold);
	T(b, 9, 2, C_WHITE, COLOR_BAR);
	T(s_sd[0].age2 ? "II" : "I", 38, 2, s_sd[0].age2 ? C_GOLD : C_GRAY, COLOR_BAR);
	hpbar(54, 0);
	hpbar(77, 1);
}

static void draw_hud(void)
{
	char b[6], *p;
	FR(0, HUD_Y, 128, 12, C_HUD);
	if (s_msg[0]) { Tc(s_msg, HUD_Y + 2, s_mcol, C_HUD); return; }
	b[0] = 'V'; num(b + 1, count(0, U_VIL, false));
	T(b, 2, HUD_Y + 2, C_SKIN, C_HUD);
	b[0] = 'S'; num(b + 1, count(0, U_SWD, false));
	T(b, 22, HUD_Y + 2, C_STEEL, C_HUD);
	b[0] = 'K'; num(b + 1, count(0, U_KNT, false));
	T(b, 46, HUD_Y + 2, C_ORANGE, C_HUD);
	if (s_sd[0].nq) {
		int ty = s_sd[0].q[0], tot = train_time(0, ty);
		b[0] = ty == U_VIL ? 'V' : ty == U_SWD ? 'S' : 'K'; b[1] = 0;
		T(b, 70, HUD_Y + 2, C_GOLD, C_HUD);
		FR(78, HUD_Y + 4, 30, 4, C_STONED);
		FR(78, HUD_Y + 4, (tot - s_sd[0].tt) * 30 / tot, 4, C_GOLD);
		p = cat(b, "+");
		num(p, s_sd[0].nq - 1);
		if (s_sd[0].nq > 1) T(b, 112, HUD_Y + 2, C_GRAY, C_HUD);
	} else T("READY", 82, HUD_Y + 2, C_GRAY, C_HUD);
}

static void box(int x, int y, int w, int h, uint16_t edge)
{
	clip(0, 0, 128, 128);
	FR(x, y, w, h, C_HUD);
	frame(x, y, w, h, edge);
	frame(x + 1, y + 1, w - 2, h - 2, C_STONED);
}

static void draw_pause(void)
{
	static const char *const it[4] = { "RESUME", "HELP", "RESTART", "MAIN MENU" };
	int i;
	box(22, 30, 84, 66, C_GOLD);
	Tc("PAUSED", 35, C_GOLD, C_HUD);
	for (i = 0; i < 4; i++) {
		uint16_t bg = i == s_psel ? C_SEL : C_HUD;
		FR(26, 47 + i * 11, 76, 10, bg);
		Tc(it[i], 48 + i * 11, i == s_psel ? C_WHITE : C_GRAY, bg);
	}
}

static void draw_over(void)
{
	char b[22], *p;
	int sec = (int)(s_steps / 10);
	box(6, 28, 116, 70, s_win ? C_GREEN : C_RED);
	UI_PrintString(s_win ? "VICTORY!" : "DEFEAT!", (uint8_t)(s_win ? 16 : 22), 33, s_win ? C_GOLD : C_RED, C_HUD, 2);
	p = cat(b, "TIME ");
	p = num(p, sec / 60);
	*p++ = ':';
	*p++ = (char)('0' + sec % 60 / 10);
	*p++ = (char)('0' + sec % 10);
	p = cat(p, "  AGE ");
	cat(p, s_sd[0].age2 ? "II" : "I");
	Tc(b, 53, C_WHITE, C_HUD);
	p = cat(b, "KILLED ");
	p = num(p, s_sd[0].kills);
	p = cat(p, " LOST ");
	num(p, s_sd[0].lost);
	Tc(b, 63, C_WHITE, C_HUD);
	p = cat(b, "VS ");
	cat(p, s_facn[s_sd[1].fac]);
	Tc(b, 73, C_GRAY, C_HUD);
	Tc("5/*=NEW EXIT=MENU", 85, C_GOLD, C_HUD);
}

static void minimap(int x0, int y0)
{
	int c, r;
	clip(0, 0, 128, 128);
	for (r = 0; r < MH; r++) for (c = 0; c < MW; c++) {
		static const uint16_t col[7] = { C_GRASS, C_WATER, C_STONE, C_ROCK, C_LEAF, C_GOLD, C_WHITE };
		int k = tile_at(c, r);
		FR(x0 + c * 2, y0 + r * 2, 2, 2, k == T_CASTLE ? (castle_of(c, r) ? C_RED : C_BLUE) : col[k]);
	}
	frame(x0 - 1, y0 - 1, 34, 28, C_STONED);
}

static void draw_menu(void)
{
	static const char *const lab[5] = { "PLAY", "MAP", "FACT", "DIFF", "HELP" };
	int i;
	char b[24], *p;
	minimap(48, 15);
	clip(0, 0, 128, 128);
	FR(0, 43, 128, 85, COLOR_BG);
	for (i = 0; i < 5; i++) {
		int y = 45 + i * 12;
		uint16_t bg = i == s_sel ? C_SEL : COLOR_BG;
		FR(2, y - 1, 124, 11, bg);
		p = cat(b, lab[i]);
		if (i == 1) { p = cat(p, ": "); cat(p, s_mapn[s_map]); }
		if (i == 2) { p = cat(p, ": "); cat(p, s_facn[s_fac]); }
		if (i == 3) { p = cat(p, ": "); cat(p, s_difn[s_diff]); }
		T(b, 10, y + 1, i == s_sel ? C_WHITE : C_GRAY, bg);
		if (i == s_sel) T(i >= 1 && i <= 3 ? "<>" : ">", i >= 1 && i <= 3 ? 112 : 118, y + 1, C_GOLD, bg);
	}
	Tc(s_facd[s_fac], 106, C_GOLD, COLOR_BG);
	Tc("2/8 SEL 4/6 SET 5 OK", 118, C_GRAY, COLOR_BG);
}

static const char *const s_help[3][9] = {
	{ "2 4 6 8  MOVE CURSOR", "1  TRAIN VILLAGER", "3  TRAIN SWORDSMAN", "7  TRAIN KNIGHT", "9  BUILD TOWER",
	  "5  RALLY / ATTACK", "0  UPGRADE AGE II", "MENU  PAUSE", "EXIT  PAUSE / BACK" },
	{ "UNIT    GOLD  HP ATK", "VILLAGER  50  25  -", " GATHERS GOLD MAX 5", "SWORD     60  60  6", "KNIGHT   100 100 10",
	  " KNIGHT SIEGE X2", "TOWER     80 120  6", " SHOOTS ARROWS", "AGE II 200 SIEGE X3" },
	{ "TEUTONS", " KNIGHT+ CASTLE+33%", "BRITONS", " TOWER RANGE+ ATK+", "VIKINGS", " SWORD 45G FASTER",
	  "BYZANTINES", " GOLD+ TOWER 60G", "ARMY MAX 18 UNITS" },
};
static const char *const s_helpt[3] = { "CONTROLS", "UNIT STATS", "FACTIONS" };

static void draw_help(void)
{
	int i;
	char b[4];
	FR(0, 12, 128, 116, COLOR_BG);
	T(s_helpt[s_page], 4, 14, C_GOLD, COLOR_BG);
	b[0] = (char)('1' + s_page); b[1] = '/'; b[2] = '3'; b[3] = 0;
	T(b, 106, 14, C_GRAY, COLOR_BG);
	FR(4, 23, 120, 1, C_STONED);
	for (i = 0; i < 9; i++) {
		const char *s = s_help[s_page][i];
		uint16_t c = C_WHITE;
		if (s[0] == ' ') c = C_GRAY;
		else if (s_page == 2 && i < 8) c = C_BLUE;
		else if (s_page == 1 && i == 0) c = C_GOLD;
		T(s, 2, 27 + i * 10, c, COLOR_BG);
	}
	Tc("4/6 PAGE  EXIT BACK", 118, C_GRAY, COLOR_BG);
}

static void render(void)
{
	int t, n = 0;
	if (s_full) {
		s_full = 0;
		Clear("MINI SIEGE", "");
		if (s_ph == PH_MENU) {
			clip(0, 0, 128, 128);
			draw_castle(0, 18, 20);
			draw_castle(1, 94, 20);
			s_fmenu = 1;
		} else if (s_ph == PH_HELP) {
			s_fmenu = 1;
		} else {
			FR(0, 11, 128, 1, C_BLACK);
			mark_all();
			s_fbar = s_fhud = 1;
			if (s_ph != PH_GAME) s_fover = 1;
		}
	}
	if (s_ph == PH_MENU || s_ph == PH_HELP) {
		if (s_fmenu) { s_fmenu = 0; if (s_ph == PH_MENU) draw_menu(); else draw_help(); }
		return;
	}
	for (t = 0; t < NT; t++) {
		if (!bit(s_dirty, t)) continue;
		if (s_ph == PH_GAME && n >= 48) break;
		s_dirty[t >> 3] = (uint8_t)(s_dirty[t >> 3] & ~(1u << (t & 7)));
		draw_tile(t);
		n++;
	}
	if (s_fbar) { s_fbar = 0; draw_bar(); }
	if (s_fhud) { s_fhud = 0; draw_hud(); }
	if (s_fover) {
		s_fover = 0;
		if (s_ph == PH_PAUSE) draw_pause();
		else if (s_ph == PH_OVER) draw_over();
	}
}

/* ------------------------------------------------------------- hooks */

static void enter(void)
{
	s_rng ^= (uint32_t)Random(32768) * 40503u;
	if (!s_rng) s_rng = 2463534242u;
	s_ph = PH_MENU;
	s_sel = 0;
	s_diff = 1;
	s_full = 1;
}

static void leave(void)
{
}

static void move_cur(int dc, int dr)
{
	int c = s_cur % MW + dc, r = s_cur / MW + dr;
	if (c < 0 || c >= MW || r < 0 || r >= MH) return;
	mark(s_cur);
	s_cur = (uint8_t)(r * MW + c);
	mark(s_cur);
}

static void game_key(int d, KEY_Code_t k)
{
	static const char *const nm[3] = { "VILLAGER", "SWORDSMAN", "KNIGHT" };
	char b[22], *p;
	int r;
	if (d == 2 || k == KEY_ACT_UP) move_cur(0, -1);
	else if (d == 8 || k == KEY_ACT_DOWN) move_cur(0, 1);
	else if (d == 4) move_cur(-1, 0);
	else if (d == 6) move_cur(1, 0);
	else if (d == 1 || d == 3 || d == 7) {
		int ty = d == 1 ? U_VIL : d == 3 ? U_SWD : U_KNT;
		r = queue_unit(0, ty);
		if (r == 1) msg_need(cost(0, ty));
		else if (r == 2) msg(ty == U_VIL ? "VILLAGER CAP 5" : "ARMY CAP 18", C_ORANGE);
		else if (r == 3) msg("QUEUE FULL", C_ORANGE);
		else { p = cat(b, nm[ty]); cat(p, " QUEUED"); msg(b, C_WHITE); RADIO_Beep(1000, 30); s_fbar = 1; }
	} else if (d == 9) {
		r = build_tower(0, s_cur);
		if (r == 0) { msg("TOWER BUILT", C_GREEN); RADIO_Beep(1200, 50); s_fbar = 1; }
		else if (r == 1) msg_need(tw_cost(0));
		else if (r == 3) msg("ENEMY LAND!", C_ORANGE);
		else if (r == 4) msg("MAX 4 TOWERS", C_ORANGE);
		else msg("CAN'T BUILD HERE", C_ORANGE);
	} else if (d == 5) {
		int c = s_cur % MW, rr = s_cur / MW;
		set_rally(0, s_cur);
		if (iabs(c - 13) + iabs(rr - 2) <= 4) msg("ATTACK!", C_RED);
		else msg("RALLY SET", C_GOLD);
		RADIO_Beep(900, 40);
	} else if (d == 0) {
		if (s_sd[0].age2) msg("ALREADY AGE II", C_GRAY);
		else if (s_sd[0].gold < 200) msg_need(200);
		else { age_up(0); msg("AGE II!", C_GOLD); RADIO_Beep(1500, 120); }
	}
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);
	bool up = d == 2 || k == KEY_ACT_UP, dn = d == 8 || k == KEY_ACT_DOWN, ok = d == 5 || k == KEY_ACT_MENU;

	s_rng += gAppsUptimeMs;
	if (!s_rng) s_rng = 1;
	switch (s_ph) {
	case PH_MENU:
		if (k == KEY_ACT_EXIT) return APPS_EXIT;
		if (up) s_sel = (uint8_t)((s_sel + 4) % 5);
		else if (dn) s_sel = (uint8_t)((s_sel + 1) % 5);
		else if (d == 4 || d == 6 || (ok && s_sel >= 1 && s_sel <= 3)) {
			int st = d == 4 ? -1 : 1;
			if (s_sel == 1) s_map = (uint8_t)((s_map + 3 + st) % 3);
			else if (s_sel == 2) s_fac = (uint8_t)((s_fac + 4 + st) % 4);
			else if (s_sel == 3) s_diff = (uint8_t)((s_diff + 3 + st) % 3);
			else return APPS_STAY;
		} else if (ok && s_sel == 0) { RADIO_Beep(1200, 60); new_match(); return APPS_STAY; }
		else if (ok && s_sel == 4) { s_ph = PH_HELP; s_hfrom = 0; s_page = 0; s_full = 1; return APPS_STAY; }
		else return APPS_STAY;
		s_fmenu = 1;
		break;
	case PH_HELP:
		if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU) { s_ph = s_hfrom ? PH_PAUSE : PH_MENU; s_full = 1; }
		else if (d == 4 || up) { s_page = (uint8_t)((s_page + 2) % 3); s_fmenu = 1; }
		else if (d == 6 || d == 5 || dn) { s_page = (uint8_t)((s_page + 1) % 3); s_fmenu = 1; }
		break;
	case PH_GAME:
		if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU) { s_ph = PH_PAUSE; s_psel = 0; s_fover = 1; mark(s_cur); RADIO_Beep(700, 30); }
		else game_key(d, k);
		break;
	case PH_PAUSE:
		if (up) s_psel = (uint8_t)((s_psel + 3) % 4);
		else if (dn) s_psel = (uint8_t)((s_psel + 1) % 4);
		else if (k == KEY_ACT_EXIT || (ok && s_psel == 0)) { s_ph = PH_GAME; mark_all(); s_fbar = s_fhud = 1; s_next = gAppsUptimeMs + STEP_MS; return APPS_STAY; }
		else if (ok && s_psel == 1) { s_ph = PH_HELP; s_hfrom = 1; s_page = 0; s_full = 1; return APPS_STAY; }
		else if (ok && s_psel == 2) { new_match(); return APPS_STAY; }
		else if (ok) { s_ph = PH_MENU; s_full = 1; return APPS_STAY; }
		else return APPS_STAY;
		s_fover = 1;
		break;
	default:
		if (ok && k != KEY_ACT_MENU) new_match();
		else if (k == KEY_STAR) new_match();
		else if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU) { s_ph = PH_MENU; s_full = 1; }
		break;
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	uint32_t now = gAppsUptimeMs;
	if (full) s_full = 1;
	if (s_ph == PH_GAME) {
		int n = 0;
		if ((int32_t)(now - s_next) > 600) s_next = now;
		while (s_ph == PH_GAME && (int32_t)(now - s_next) >= 0 && n++ < 3) {
			sim_step();
			s_next += STEP_MS;
		}
	}
	render();
	return APPS_STAY;
}

USER_APP("MINI SIEGE", enter, key, tick, leave,
         "2/8  CURSOR UP/DN\n"
         "4/6  CURSOR L/R\n"
         "1  VILLAGER 50G\n"
         "3  SWORDSMAN 60G\n"
         "7  KNIGHT 100G\n"
         "9  TOWER 80G\n"
         "5  RALLY / ATTACK\n"
         "0  AGE II 200G\n"
         "MENU  PAUSE\n"
         "EXIT  PAUSE / BACK");
