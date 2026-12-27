/* Open-UV5R-Mini: SIMPLE HOME, the channel's name large and nothing else, and it can be the home screen (APP_HOME).
 * The idea of a name-only screen is emuehlstein's (Open-UV5R-Mini pull request 92).
 *
 * It works on the selected side, as the main screen does (APP_* in app/apps.h), so the receiver, squelch and audio
 * are as usual and PTT transmits on what it shows; the screen stays while transmitting.
 *
 * Keys: = the monitor (the squelch open while it is down); UP/DOWN the next channel (a frequency step in VFO mode); three digits a channel number (in VFO mode a frequency: MHz, * for the point, MENU or a pause sets it); V/M channel or VFO
 * mode; MENU the app's own short menu; EXIT drops typed digits, else leaves (as the home screen it stays).
 *
 * The menu lists what its owner chose: settings, SCAN, LOCK KEYS and APPS (the radio's APPS list). V/M in it opens the list to choose from. It has
 * no way to the radio's own menu except the APPS row: the home screen keeps a lent radio to what is listed. That guards
 * against accidents only, as EXIT held at power-on starts the normal screen. The keys are locked with the radio's own lock (* held). */
#include "app/userapp.h"
#include "app/app.h"
#include "app/keys.h"
#include "app/appdata.h"
#include "app/menu.h"
#include "module/feature.h"
#include "radio/radio.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/screen_apps.h"
#include "ui/screen_main.h"

#define APP_HOME 1

/* The colors are the theme's (the THEME app): read each time it draws, so a change shows at the next redraw. The
 * defaults stand for an older system. */
static const ThemeFeature_t *s_theme;
static const uint16_t        s_defaults[THEME_COUNT] = { THEME_DEFAULT_BG, THEME_DEFAULT_BAR, THEME_DEFAULT_TEXT, THEME_DEFAULT_DIM,
	THEME_DEFAULT_FAINT, THEME_DEFAULT_ACCENT, THEME_DEFAULT_INFO, THEME_DEFAULT_RX, THEME_DEFAULT_TX, THEME_DEFAULT_WARN };
static uint16_t th(unsigned role) { return s_theme ? s_theme->get(role) : s_defaults[role]; }
#undef COLOR_BG
#undef COLOR_TEXT
#undef COLOR_DIM
#undef COLOR_ACCENT
#undef COLOR_RX
#undef COLOR_WARN
#define COLOR_BG     th(THEME_BG)
#define COLOR_TEXT   th(THEME_TEXT)
#define COLOR_DIM    th(THEME_DIM)
#define COLOR_ACCENT th(THEME_ACCENT)
#define COLOR_RX     th(THEME_RX)
#define COLOR_WARN   th(THEME_WARN)

#define CHAR_W 6                         /* a letter of UI_PrintString at size 1 */

static char     s_big[14], s_small[14];
static int      s_typed, s_typed_n, s_state = -1;
static char     s_fe[8];                 /* VFO mode: digits typed, the MHz then the decimals (10 Hz) */
static uint8_t  s_fe_n, s_fe_dot;        /* how many; how many are the MHz (0: three) */
static uint16_t s_fe_ms;                 /* since the last digit */
static uint16_t s_look_ms;
static bool     s_draw, s_full;

static void copy(char *d, const char *s, unsigned n)
{
	while (n-- > 1 && *s)
		*d++ = *s++;
	*d = 0;
}

static unsigned len(const char *s)
{
	unsigned n = 0;

	while (s[n])
		n++;
	return n;
}

/* Each line has a slot that remembers where it was drawn, so that a new text goes over the old one and clears only
 * what the old one covered beyond it: the screen does not go blank in between. */
enum { SLOT_NAME, SLOT_SMALL, SLOT_STATE, SLOT_HINT, SLOTS };
typedef struct { int x, y, w, h; } Spot_t;
static Spot_t s_old[SLOTS];

static void wipe(void)
{
	ST7735S_FillRect(0, 0, 128, 128, COLOR_BG);
	for (int i = 0; i < SLOTS; i++)
		s_old[i].w = 0;
}

/* centered, as large as the width lets it be; no text clears the slot */
static void line(const char *t, int y, int most, uint16_t color, int slot)
{
	int n = (int)len(t), size = most, x = 0, w = 0, h = 8;
	Spot_t o = s_old[slot];
	uint16_t bg = COLOR_BG;

	if (n) {
		while (size > 1 && n * CHAR_W * size > 128)
			size--;
		w = n * CHAR_W * size;
		x = (128 - w) / 2;
		h = 8 * size;
	}
	if (o.w && (o.y != y || o.h != h || !n)) {          /* not where it was: all of the old one goes */
		ST7735S_FillRect((uint8_t)o.x, (uint8_t)o.y, (uint8_t)o.w, (uint8_t)o.h, bg);
		o.w = 0;
	}
	if (n)
		UI_PrintString(t, (uint8_t)x, (uint8_t)y, color, bg, (uint8_t)size);
	if (o.w && o.x < x)
		ST7735S_FillRect((uint8_t)o.x, (uint8_t)y, (uint8_t)(x - o.x), (uint8_t)h, bg);
	if (o.w && o.x + o.w > x + w)
		ST7735S_FillRect((uint8_t)(x + w), (uint8_t)y, (uint8_t)(o.x + o.w - x - w), (uint8_t)h, bg);
	s_old[slot].x = x;
	s_old[slot].y = y;
	s_old[slot].w = w;
	s_old[slot].h = h;
}

/* ---- the menu's rows: a setting's id, or one of these */
enum { ROW_SCAN = 250, ROW_LOCK = 251, ROW_APPS = 252 };
#define ROWS_MAX 24u
#define SHOWN    7                       /* rows on the screen */
enum { AT_HOME, AT_MENU, AT_PICK };

static const MenuFeature_t    *s_menu;       /* 0: an older system, MENU leaves the app */
static const StorageFeature_t *s_store;
static uint8_t s_rows[ROWS_MAX], s_n;        /* the chosen ones */
static int     s_at, s_sel, s_edit, s_scanning, s_dirty;

static int chosen(int code);
static int offer(int k);

static bool same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

/* What the people asking for a simple radio listed (issue 58): volume, squelch, CTCSS, transmit power, auto lock and
 * scan, and the key lock to finish. */
static void defaults(void)
{
	static const char *const WANT[] = { "VOLUME", "SQUELCH", "RX TONE", "TX TONE", "TX POWER", "AUTO LOCK" };
	SetRow_t r;

	s_n = 0;
	for (unsigned w = 0; w < sizeof WANT / sizeof WANT[0] && s_menu; w++)
		for (int k = 0, id; (id = offer(k)) >= 0 && id < ROW_SCAN; k++)
			if (s_menu->get(id, &r) && same(r.name, WANT[w]) && chosen(id) < 0)
				s_rows[s_n++] = (uint8_t)id;
	s_rows[s_n++] = ROW_SCAN;
	s_rows[s_n++] = ROW_LOCK;
	s_rows[s_n++] = ROW_APPS;
}

#define KEY_ROWS 0x534D5048u             /* "SMPH": the record of the chosen rows */

static void load(void)
{
	uint8_t b[ROWS_MAX + 1u];

	if (s_store && s_store->load(KEY_ROWS, b, sizeof b) == sizeof b && b[0] <= ROWS_MAX) {
		s_n = 0;
		for (unsigned i = 0; i < b[0]; i++)
			s_rows[s_n++] = b[1u + i];
	} else
		defaults();
}

/* at most one save in 5 s: tried again from the tick until it is taken */
static void save(void)
{
	uint8_t b[ROWS_MAX + 1u] = { s_n };

	for (unsigned i = 0; i < s_n; i++)
		b[1u + i] = s_rows[i];
	s_dirty = s_store && s_store->save(KEY_ROWS, b, sizeof b) != sizeof b;
}

static int chosen(int code)
{
	for (int i = 0; i < s_n; i++)
		if (s_rows[i] == code)
			return i;
	return -1;
}

/* the k-th of all there is to choose from: the settings with choices or steps, then the two actions; -1 past it */
static int offer(int k)
{
	SetRow_t r;

	for (int sec = 0; sec < s_menu->sections(); sec++)
		for (int i = 0, id; (id = s_menu->row(sec, i)) >= 0; i++)
			if (id < ROW_SCAN && s_menu->get(id, &r) && (r.kind == SETK_LIST || r.kind == SETK_STEP) && !k--)
				return id;
	return k <= ROW_APPS - ROW_SCAN ? ROW_SCAN + k : -1;
}

static int count(void)
{
	int n = 0;

	if (s_at != AT_PICK)
		return s_n;
	while (offer(n) >= 0)
		n++;
	return n;
}

static const char *const ROW_NAMES[] = { "SCAN", "LOCK KEYS", "APPS" };

static void draw_menu(void)
{
	uint16_t bg = COLOR_BG;
	int n = count(), top = s_sel >= SHOWN ? s_sel - SHOWN + 1 : 0;

	ST7735S_FillRect(0, 14, 128, 114, bg);
	s_old[SLOT_HINT].w = 0;
	for (int i = 0; i < SHOWN && top + i < n; i++) {
		int at = top + i, code = s_at == AT_PICK ? offer(at) : s_rows[at], y = 18 + i * 15;
		SetRow_t r;
		const char *name = code >= ROW_SCAN && code <= ROW_APPS ? ROW_NAMES[code - ROW_SCAN] : "?";
		const char *value = "";
		uint16_t c = at == s_sel ? COLOR_ACCENT : COLOR_TEXT;

		if (code < ROW_SCAN && s_menu->get(code, &r)) {
			name = r.name;
			value = r.value;
		}
		if (s_at == AT_PICK) {
			UI_PrintString(chosen(code) >= 0 ? "*" : " ", 2, (uint8_t)y, c, bg, 1);
			UI_PrintString(name, 12, (uint8_t)y, c, bg, 1);
		} else {
			UI_PrintString(name, 2, (uint8_t)y, s_edit && at == s_sel ? COLOR_TEXT : c, bg, 1);
			if (len(value) && len(value) <= 9u)
				UI_PrintString(value, (uint8_t)(127 - (int)len(value) * CHAR_W), (uint8_t)y,
				               s_edit && at == s_sel ? COLOR_WARN : COLOR_DIM, bg, 1);
		}
	}
	if (!n)
		line("V/M TO CHOOSE", 60, 1, COLOR_DIM, SLOT_HINT);
}

/* UP/DOWN on the setting being changed */
static void change(int code, int dir)
{
	SetRow_t r;
	char v[8];

	if (!s_menu->get(code, &r))
		return;
	if (r.kind == SETK_STEP)
		v[0] = dir > 0 ? '+' : '-', v[1] = 0;
	else if (r.a > 0)
		*APPS_PutInt(v, (r.b < 0 ? 0 : r.b + r.a + dir) % r.a) = 0;
	else
		return;
	if (s_menu->put(code, v))
		RADIO_Beep(400, 120);
}

static void home(void)
{
	s_at = AT_HOME;
	s_edit = 0;
	s_full = true;
}

static AppsResult_t menu_key(KEY_Code_t k)
{
	int n = count(), dir = k == KEY_ACT_UP ? 1 : k == KEY_ACT_DOWN ? -1 : 0;

	if (k == KEY_ACT_EXIT) {
		if (s_edit)
			s_edit = 0;
		else if (s_at == AT_PICK)
			s_at = AT_MENU, s_sel = 0, save();
		else
			home();
	} else if (dir && s_edit)
		change(s_rows[s_sel], dir);
	else if (dir && n)
		s_sel = (s_sel - dir + n) % n;           /* UP is the row above */
	else if (k == KEY_VM && s_at == AT_MENU)
		s_at = AT_PICK, s_sel = 0, s_edit = 0;
	else if (k == KEY_ACT_MENU && s_at == AT_PICK) {
		int code = offer(s_sel), i = chosen(code);
		if (i >= 0) {
			for (; i + 1 < s_n; i++)
				s_rows[i] = s_rows[i + 1];
			s_n--;
		} else if (s_n < ROWS_MAX && code >= 0)
			s_rows[s_n++] = (uint8_t)code;
		else
			RADIO_Beep(400, 120);
	} else if (k == KEY_ACT_MENU && n) {
		int code = s_rows[s_sel];
		if (code == ROW_SCAN) {
			home();
			s_menu->scan(1);
		} else if (code == ROW_LOCK) {
			home();
			s_menu->keylock(1);                  /* the radio's own: its bar shows the padlock, * held unlocks */
		} else if (code == ROW_APPS) {
			home();
			if (!s_menu->open("APPS", -1))
				return APPS_STAY;
			return APPS_EXIT;                    /* the system opens the radio's APPS list and comes back */
		} else
			s_edit = !s_edit;
	}
	return APPS_STAY;
}

/* A frequency typed in VFO mode, as the stock screen takes it: three digits of MHz (or fewer, then * for the point),
 * then up to five decimals. It is set at eight digits, on MENU, or after a pause once three decimals are in. */
/* the digits typed, of either kind, are dropped */
static void fe_clear(void) { s_typed = s_typed_n = s_fe_n = s_fe_dot = 0; s_fe_ms = 0; }

static void fe_set(void)
{
	uint32_t f = 0;

	for (unsigned i = 0; i < (s_fe_dot ? s_fe_dot : 3u) + 5u; i++)
		f = f * 10u + (i < s_fe_n ? (uint32_t)(s_fe[i] - '0') : 0u);
	fe_clear();
	if (!APP_TuneFreq(f))
		RADIO_Beep(400, 120);
}

static void fe_digit(int d)
{
	unsigned mhz = s_fe_dot ? s_fe_dot : 3u;

	s_fe[s_fe_n++] = (char)('0' + d);
	s_fe_ms = 0;
	if (s_fe_n >= mhz + 5u)
		fe_set();
}

/* "CH-007", or "CH 12_" for the digits typed so far: the last n places hold the digits of v */
static void ch_text(char *t, char sep, unsigned v, unsigned n)
{
	t[0] = 'C', t[1] = 'H', t[2] = sep, t[3] = t[4] = t[5] = '_', t[6] = 0;
	while (n--) {
		t[3 + n] = (char)('0' + v % 10u);
		v /= 10u;
	}
}

/* what to show now; true: it changed */
static bool look(void)
{
	char big[14] = "", small[14] = "";
	int ch = APP_Channel();
	bool changed = false;

	if (ch >= 0) {
		const char *name = APP_ChannelName();
		unsigned k = (unsigned)ch + 1u;
		char num[7];

		ch_text(num, '-', k, 3);

		if (name && name[0] && name[0] != ' ') {
			copy(big, name, sizeof big);
			copy(small, num, sizeof small);
		} else
			copy(big, num, sizeof big);
	} else {
		UI_FormatFreq(big, gVfo.freq);
		copy(small, "VFO", sizeof small);
	}
	if (s_fe_n) {                        /* the frequency being typed */
		unsigned mhz = s_fe_dot ? s_fe_dot : 3u, e = s_fe_n > mhz + 3u ? s_fe_n : mhz + 3u, o = 0;

		for (unsigned i = 0; i < e && o < sizeof big - 2; i++) {
			if (i == mhz)
				big[o++] = '.';
			big[o++] = i < s_fe_n ? s_fe[i] : '-';
		}
		big[o] = 0;
		copy(small, "VFO", sizeof small);
	}
	if (s_typed_n) {                     /* the number being typed, where the channel's number was */
		ch_text(small, ' ', (unsigned)s_typed, (unsigned)s_typed_n);
	}
	changed = !same(big, s_big) || !same(small, s_small);
	copy(s_big, big, sizeof s_big);
	copy(s_small, small, sizeof s_small);
	return changed;
}

static void draw_name(void)
{
	line(s_big, 42, 4, COLOR_TEXT, SLOT_NAME);
	line(s_small, 84, 1, COLOR_DIM, SLOT_SMALL);
}

static void draw_state(void)
{
	if (s_state == 1)
		line("RECEIVING", 106, 2, COLOR_RX, SLOT_STATE);
	else if (s_state == 2)
		line("SENDING", 106, 2, COLOR_WARN, SLOT_STATE);
	else if (s_scanning)
		line("SCANNING", 106, 2, COLOR_ACCENT, SLOT_STATE);
	else
		line("", 0, 1, COLOR_DIM, SLOT_STATE);
}

static void enter(void)
{
	s_theme = (const ThemeFeature_t *)SYS_Feature(SYS_FEATURE_THEME, 1);
	s_menu = (const MenuFeature_t *)SYS_Feature(SYS_FEATURE_MENU, 1);
	s_store = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	load();
	s_at = AT_HOME;
	s_sel = s_edit = s_scanning = s_dirty = 0;
	for (int i = 0; i < SLOTS; i++)
		s_old[i].w = 0;
	fe_clear();
	s_state = -1;
	s_look_ms = 0;
	s_big[0] = s_small[0] = 0;
}

static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_draw = true;
	if (k == KEY_EQUALS && s_at == AT_HOME && s_menu) {      /* the monitor: open while it is down */
		s_menu->monitor();
		return APPS_STAY;
	}
	if (s_at != AT_HOME) {
		AppsResult_t r = menu_key(k);
		if (s_at != AT_HOME && r == APPS_STAY)
			draw_menu();
		return r;
	}
	if (s_scanning) {                            /* UP/DOWN turn it, any other key stops it there */
		s_menu->scan(k == KEY_ACT_UP ? 1 : k == KEY_ACT_DOWN ? -1 : 0);
		return APPS_STAY;
	}
	if (d >= 0 && APP_ChannelMode()) {
		s_typed = s_typed * 10 + d;
		if (++s_typed_n == 3) {
			if (!APP_TuneChannel(s_typed - 1))
				RADIO_Beep(400, 120);
			s_typed = s_typed_n = 0;
		}
	} else if (d >= 0) {
		fe_digit(d);
	} else if (k == KEY_STAR && s_fe_n >= 1 && s_fe_n <= 4 && !s_fe_dot) {
		s_fe_dot = s_fe_n;
	} else if (k == KEY_ACT_MENU && s_fe_n) {
		fe_set();
	} else if (k == KEY_ACT_MENU) {
		if (!s_menu)
			return APPS_EXIT;
		s_typed = s_typed_n = 0;
		s_at = AT_MENU;
		s_sel = 0;
		s_full = true;
	} else if (k == KEY_ACT_EXIT) {
		if (!s_typed_n && !s_fe_n && !(s_menu && s_menu->is_home()))
			return APPS_EXIT;
		fe_clear();
	} else if (k == KEY_VM) {
		fe_clear();
		APP_SetChannelMode(!APP_ChannelMode());
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		fe_clear();
		APP_Step(k == KEY_ACT_UP ? +1 : -1);
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	RadioState_t r = RADIO_State();
	int state = r == RADIO_TX ? 2 : r == RADIO_RX_OPEN ? 1 : 0;
	int scanning = s_menu ? s_menu->scanning() : 0;

	if (s_dirty && (s_look_ms = (uint16_t)(s_look_ms + APP_TICK_MS)) >= 200u && s_at == AT_HOME)
		save();
	if (s_fe_n) {                                /* a pause after three decimals sets it */
		s_fe_ms = (uint16_t)(s_fe_ms + APP_TICK_MS);
		if (s_fe_ms >= 1500u && s_fe_n >= (s_fe_dot ? s_fe_dot : 3u) + 3u)
			fe_set();
	}
	full = full || s_full;
	s_full = false;
	if (s_at != AT_HOME) {                       /* the menu is drawn as keys change it */
		if (full) {
			wipe();
			UI_TitleBar(s_at == AT_PICK ? "CHOOSE" : "MENU", "");
			draw_menu();
		}
		return APPS_STAY;
	}
	if ((scanning != 0) != s_scanning) {
		s_scanning = scanning != 0;
		s_state = -1;
	}
	if (full) {
		wipe();
		UI_TitleBar("", "");
		s_state = -1;
	}
	s_look_ms = (uint16_t)(s_look_ms + APP_TICK_MS);
	if (full || s_draw || s_look_ms >= 200u) {       /* the channel can change under it: the web page, CHIRP */
		s_look_ms = 0;
		s_draw = false;
		if (look() || full)
			draw_name();
	}
	if (state != s_state) {
		s_state = state;
		draw_state();
	}
	return APPS_STAY;
}

static bool own_rx(void) { return true; }          /* a signal does not put the call bar over it: it says so itself */

USER_APP_FULL("SIMPLE HOME", enter, key, tick, leave, false, true, "UP/DN  CH OR STEP\n123  CH, MHZ*KHZ\nV/M  VFO/MR\nMENU  SHORT MENU\nV/M IN MENU: CHOOSE\n=  MONITOR\nHOLD *  KEY LOCK", own_rx);
