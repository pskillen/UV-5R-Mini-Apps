/* Open-UV5R-Mini: LOCKEE, a radio locked to a few channels, for children, a company or an event: whoever holds it can
 * only step through the channels its owner chose, transmit, turn the volume knob and turn it off and on.
 *
 * It is a home screen (APP_HOME, docs/HOME-APPS.md): set as HOME APP it opens at power-on and never leaves by itself.
 * No VFO, no A/B, no dual watch (an app with the receiver to itself: dual watch waits while it is open), no menu.
 * The owner's PIN (4 digits, MENU on the main screen) opens its settings: the first and the last channel, a new PIN,
 * and the radio's own menu (leaving that menu comes back here, locked).
 *
 * It guards against fingers, not against someone who knows the radio: EXIT held at power-on starts the normal screen
 * for that run, and the web page and CHIRP can program the radio over the cable as before.
 *
 * Keys: UP / DOWN the next channel in the range (empty memories skipped), PTT transmits on the channel shown, MENU
 * asks for the PIN; the volume is the knob's. The radio's own key lock (* held) works as everywhere: only PTT
 * then. In the settings UP / DOWN choose, digits type a channel, MENU changes, EXIT locks. BELOW NAME: nothing, the
 * channel's number, or LINE 1 and LINE 2, the owner's text typed here as on a phone. The bottom line has our PTT-ID
 * while transmitting and the other station's while it is heard (MenuFeature_t revision 2, a newer system). ABOUT there (the
 * owner's only) says how it behaves, what to do with a forgotten PIN, and its limits. Wrong PIN three times: a
 * minute's wait. The settings lock themselves after a minute alone. */
#include "app/userapp.h"
#include "app/app.h"
#include "app/keys.h"
#include "app/appdata.h"
#include "module/feature.h"
#include "radio/radio.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/screen_apps.h"
#include "ui/textentry.h"
#include "driver/extflash.h"

#define APP_HOME    1
#define APP_VERSION "1.3"
#define APP_AUTHOR  "@michalsiman"
#define APP_SYSTEM  "1.0.26"
#define APP_WARN    "Guards against fingers only: EXIT held at power-on starts the normal screen. Keep the PIN."

#define CHAR_W 6                         /* a letter of UI_PrintString at size 1 */

/* ---- what is kept: the PIN, the range of channels (0-based), what shows below the name */
#define KEY_REC 0x4C4B4532u              /* "LKE2" */
#define KEY_OLD 0x4C4B4531u              /* "LKE1", 1.0 and 1.1: the PIN and the range only (Old_t) */
#define TEXT_MAX 21u                     /* a line of the owner's text: a row of the screen */
enum { BELOW_NONE, BELOW_NUMBER, BELOW_TEXT, BELOWS };
typedef struct {
	uint8_t  pin[4];                     /* digits */
	uint16_t first, last;
	uint8_t  below;                      /* BELOW_*: under the channel's name */
	uint8_t  spare;
	char     text[2][TEXT_MAX + 1u];     /* BELOW_TEXT: two lines, centered */
} Rec_t;
typedef struct {
	uint8_t  pin[4];
	uint16_t first, last;
	uint8_t  spare[2];
} Old_t;

static const StorageFeature_t *s_store;
static Rec_t s_rec;
static bool  s_dirty;

enum { ST_MAIN, ST_PIN, ST_ADMIN, ST_NEWPIN, ST_AGAIN, ST_ABOUT, ST_EDIT };
static int      s_st;
static uint8_t  s_in[4], s_in_n;         /* the digits typed */
static uint8_t  s_new[4];                /* a new PIN, until it is typed again */
static uint8_t  s_wrong;                 /* wrong PINs in a row */
static uint32_t s_wait_ms;               /* after three: no PIN until this is 0 */
static uint32_t s_idle_ms;               /* since the last key, in the PIN and the settings */
static uint16_t s_look_ms, s_save_ms;
static bool     s_have;                  /* a PIN was chosen: the app is locked */
static int      s_sel, s_num, s_num_n;   /* the settings' row; a channel number being typed */
static int      s_state = -1;            /* receiving / sending, as drawn */
static bool     s_full, s_draw, s_none;  /* s_none: no channel in the range has anything in it */
static char     s_big[14], s_small[2][TEXT_MAX + 1u];   /* as drawn */
static TextEntry_t s_te;                 /* ST_EDIT: line s_line of the text, typed into s_ebuf */
static char     s_ebuf[TEXT_MAX + 1u];
static int      s_line;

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

static bool same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

/* "007" */
static char *put3(char *o, int v)
{
	o[0] = (char)('0' + v / 100 % 10);
	o[1] = (char)('0' + v / 10 % 10);
	o[2] = (char)('0' + v % 10);
	o[3] = 0;
	return o + 3;
}

/* ---- drawing: each line has a slot that remembers where it was, so a new text clears only what the old one covered */
enum { SLOT_NAME, SLOT_SMALL, SLOT_SMALL2, SLOT_STATE, SLOT_NOTE, SLOT_PTTID, SLOTS };
typedef struct { int x, y, w, h; } Spot_t;
static Spot_t s_old[SLOTS];

static void wipe(const char *title)
{
	ST7735S_FillRect(0, 0, 128, 128, COLOR_BG);
	UI_TitleBar(title, "");
	for (int i = 0; i < SLOTS; i++)
		s_old[i].w = 0;
}

/* centered, as large as the width lets it be (most at most); "" clears the slot */
static void line(const char *t, int y, int most, uint16_t color, int slot)
{
	int n = (int)len(t), size = most, x = 0, w = 0, h = 8;
	Spot_t o = s_old[slot];

	if (n) {
		while (size > 1 && n * CHAR_W * size > 128)
			size--;
		w = n * CHAR_W * size;
		x = (128 - w) / 2;
		h = 8 * size;
	}
	if (o.w && (o.y != y || o.h != h || !n)) {
		ST7735S_FillRect((uint8_t)o.x, (uint8_t)o.y, (uint8_t)o.w, (uint8_t)o.h, COLOR_BG);
		o.w = 0;
	}
	if (n)
		UI_PrintString(t, (uint8_t)x, (uint8_t)y, color, COLOR_BG, (uint8_t)size);
	if (o.w && o.x < x)
		ST7735S_FillRect((uint8_t)o.x, (uint8_t)y, (uint8_t)(x - o.x), (uint8_t)h, COLOR_BG);
	if (o.w && o.x + o.w > x + w)
		ST7735S_FillRect((uint8_t)(x + w), (uint8_t)y, (uint8_t)(o.x + o.w - x - w), (uint8_t)h, COLOR_BG);
	s_old[slot].x = x;
	s_old[slot].y = y;
	s_old[slot].w = w;
	s_old[slot].h = h;
}

/* ---- keeping it */
static void save(void)
{
	s_dirty = !s_store || s_store->save(KEY_REC, &s_rec, sizeof s_rec) != sizeof s_rec;
	if (!s_store)
		s_dirty = false;                 /* an older system: it lasts until the radio is turned off */
}

static bool valid(const uint8_t pin[4], uint16_t first, uint16_t last)
{
	return first <= last && last < CHANNEL_COUNT && pin[0] <= 9 && pin[1] <= 9 && pin[2] <= 9 && pin[3] <= 9;
}

static bool load(void)
{
	Rec_t r;
	Old_t o;

	if (s_store && s_store->load(KEY_REC, &r, sizeof r) == sizeof r && valid(r.pin, r.first, r.last)) {
		s_rec = r;
		s_rec.text[0][TEXT_MAX] = s_rec.text[1][TEXT_MAX] = 0;
		if (s_rec.below >= BELOWS)
			s_rec.below = BELOW_NUMBER;
		return true;
	}
	memset(&s_rec, 0, sizeof s_rec);
	s_rec.below = BELOW_NUMBER;          /* as 1.0 and 1.1 showed it */
	if (s_store && s_store->load(KEY_OLD, &o, sizeof o) == sizeof o && valid(o.pin, o.first, o.last)) {
		memcpy(s_rec.pin, o.pin, sizeof o.pin);   /* an older version's: kept, and saved the new way */
		s_rec.first = o.first;
		s_rec.last = o.last;
		s_dirty = true;
		return true;
	}
	s_rec.first = 0;                     /* PMR446's 16 channels in memories 1 to 16 is the usual case */
	s_rec.last = 15;
	return false;
}

/* ---- the channel: always a memory in the range */
static bool in_range(int ch) { return ch >= (int)s_rec.first && ch <= (int)s_rec.last; }

/* the next memory with something in it from ch in dir, round the range; false: none */
static bool step(int ch, int dir)
{
	int n = (int)s_rec.last - (int)s_rec.first + 1;

	if (!in_range(ch))
		ch = dir > 0 ? (int)s_rec.first - 1 : (int)s_rec.last + 1;
	for (int i = 0; i < n; i++) {
		ch += dir;
		if (ch > (int)s_rec.last)
			ch = s_rec.first;
		if (ch < (int)s_rec.first)
			ch = s_rec.last;
		if (APP_TuneChannel(ch))
			return true;
	}
	return false;
}

/* back into the range if anything (the web page, CHIRP, the radio's menu) took it out */
static void hold(void)
{
	if (RADIO_State() == RADIO_TX)
		return;
	if (!APP_ChannelMode())
		APP_SetChannelMode(true);
	if (!APP_ChannelMode() || !in_range(APP_Channel()))
		s_none = !step(-1, 1);
	else
		s_none = false;
}

/* ---- PTT-ID on the bottom line: ours while transmitting, if the radio sends one (app.c ptt_id_start), and the other
 * station's while it is heard, for the system's hang time after (3 to 10 s); else nothing. Ours is sent when the channel asks for it (channel byte 13: bit 0 at the start, bit 1 at the end) and the ANI
 * block lets it (external 0xA000 byte 6, the same bits); the codes are at 0xA180 (start) and 0xA190 (end), 0-15
 * each (0-9, A-D, *, #), 0xFF ends (store/settings.h). Read again every few seconds: the web page or CHIRP can change
 * them. */
#define FLASH_ANI     0xA000u
#define FLASH_UP_CODE 0xA180u
#define FLASH_DN_CODE 0xA190u
static uint8_t  s_ani6, s_code[2][16];
static uint16_t s_id_ms;
static char     s_pttid[22];
#if defined(MENU_FEATURE_REV) && MENU_FEATURE_REV >= 2
static const MenuFeature_t *s_heard;     /* a system that gives the DTMF heard (MenuFeature_t revision 2), or 0 */
#endif

static void read_pttid(void)
{
	uint8_t ani[7];

	EXTFLASH_Read(FLASH_ANI, ani, sizeof ani);
	s_ani6 = ani[6];
	EXTFLASH_Read(FLASH_UP_CODE, s_code[0], sizeof s_code[0]);
	EXTFLASH_Read(FLASH_DN_CODE, s_code[1], sizeof s_code[1]);
}

/* the bottom line: "TX ID 123" while we transmit with a PTT-ID (the start's code, the end's if only that is sent),
 * "RX ID 456" while the DTMF heard lasts, else "" */
static void pttid_text(char *t)
{
	static const char DIGITS[] = "0123456789ABCD*#";
	const Vfo_t *v = APP_Vfo();
	unsigned on = (v ? v->ptt_id : 0u) & s_ani6 & 3u, w = (on & 1u) ? 0u : 1u;
	char *o;

	t[0] = 0;
	if (s_none)
		return;
	if (RADIO_State() == RADIO_TX) {
		if (!on || s_code[w][0] > 15u)
			return;
		o = Put(t, "TX ID ");
		for (unsigned i = 0; i < 14u && s_code[w][i] <= 15u; i++)
			*o++ = DIGITS[s_code[w][i]];
		*o = 0;
		return;
	}
#if defined(MENU_FEATURE_REV) && MENU_FEATURE_REV >= 2
	if (s_heard && s_heard->dtmf) {
		const char *h = s_heard->dtmf();
		if (h && h[0])
			copy(Put(t, "RX ID "), h, 16);
	}
#endif
}

/* ---- the screens */
static const char *const ROWS[] = { "FIRST CH", "LAST CH", "BELOW NAME", "LINE 1", "LINE 2", "CHANGE PIN", "ABOUT",
	"RADIO MENU", "LOCK" };
enum { ROW_FIRST, ROW_LAST, ROW_BELOW, ROW_LINE1, ROW_LINE2, ROW_PIN, ROW_ABOUT, ROW_MENU, ROW_LOCK, NROWS };
static const char *const BELOW[] = { "NONE", "NUMBER", "TEXT" };

/* ABOUT, for the owner only (behind the PIN: it says how to get past the lock): pages of 10 lines, "*" a heading */
static const char *const ABOUT[] = {
	"*HOW IT WORKS",
	"UP/DN: THE CHANNELS",
	" OF THE RANGE ONLY,",
	" EMPTY ONES SKIPPED",
	"BOTH PTT SEND ON THE",
	" CHANNEL SHOWN",
	"NO VFO, A/B, DUAL",
	" WATCH OR MENU",
	"VOLUME: THE KNOB",
	"HOLD *: KEY LOCK",
	"*HOME SCREEN",
	"SET AS HOME APP, IT",
	" OPENS AT POWER-ON",
	"RADIO MENU HERE: THE",
	" RADIO'S OWN, THEN",
	" BACK HERE, LOCKED",
	"TO TURN IT OFF:",
	" SYSTEM, HOME APP,",
	" NORMAL",
	"",
	"*THE PIN",
	"3 WRONG: 1 MIN WAIT",
	"SETTINGS LOCK AFTER",
	" 1 MIN WITH NO KEY",
	"FORGOT IT: HOLD EXIT",
	" AT POWER-ON, SET",
	" HOME APP NORMAL,",
	" DELETE LOCKEE AND",
	" INSTALL IT AGAIN",
	"",
	"*ITS LIMITS",
	"EXIT HELD AT POWER-ON",
	" SKIPS LOCKEE ONCE",
	"CABLE PROGRAMMING",
	" STILL WORKS",
	"KEEP THESE PAGES AND",
	" THE PIN TO YOURSELF",
	"",
	"",
	"",
	"*BELOW THE NAME",
	"NONE, THE CHANNEL'S",
	" NUMBER, OR TEXT:",
	" LINE 1 AND LINE 2,",
	" UP TO 21 CHARACTERS",
	" EACH, CENTERED",
	"TYPED AS ON A PHONE:",
	" # LETTERS/DIGITS,",
	" * DELETES",
	"",
	"*PTT ID",
	"BOTTOM LINE:",
	"TX ID: OURS, WHILE",
	" SENDING, IF THE",
	" CHANNEL SENDS ONE",
	"RX ID: THE OTHER",
	" STATION'S, A FEW",
	" SECONDS AFTER IT",
	" (A NEWER SYSTEM)",
	"SET IT IN CHIRP",
	"*MISTAKES",
	"GITHUB ISSUES:",
	"MICHALSIMAN/",
	" UV-5R-MINI-APPS",
};
#define ABOUT_N    (int)(sizeof ABOUT / sizeof ABOUT[0])
#define ABOUT_PAGES ((ABOUT_N + 9) / 10)
static int s_page;

static void draw_about(void)
{
	static char t[8];
	char *o = APPS_PutInt(t, s_page + 1);

	*o++ = '/';
	APPS_PutInt(o, ABOUT_PAGES);
	UI_TitleBar("ABOUT", t);
	for (int i = 0; i < 10; i++) {
		int n = s_page * 10 + i;
		const char *l = n < ABOUT_N ? ABOUT[n] : "";
		Print(i, l[0] == '*' ? l + 1 : l, l[0] == '*' ? COLOR_ACCENT : COLOR_TEXT);
	}
}

static void draw_admin(void)
{
	for (int i = 0; i < NROWS; i++) {
		char v[14] = "";
		uint16_t c = i == s_sel ? COLOR_ACCENT : COLOR_TEXT;
		int y = 17 + i * 11;

		if (i == ROW_BELOW)
			copy(v, BELOW[s_rec.below], sizeof v);
		else if (i == ROW_LINE1 || i == ROW_LINE2) {   /* its start: 12 characters, "." if there is more */
			const char *t = s_rec.text[i - ROW_LINE1];
			copy(v, t[0] ? t : "-", 13);
			if (len(t) > 12u)
				v[11] = '.';
		} else if (i == ROW_FIRST || i == ROW_LAST) {
			if (i == s_sel && s_num_n) {         /* the digits typed so far, at the right: "_12" */
				put3(v, s_num);
				for (int k = 0; k < 3 - s_num_n; k++)
					v[k] = '_';
			} else
				put3(v, (i == 0 ? s_rec.first : s_rec.last) + 1);
		}
		ST7735S_FillRect(0, (uint8_t)(y - 1), 128, 11, i == s_sel ? COLOR_BAR : COLOR_BG);
		UI_PrintString(ROWS[i], 4, (uint8_t)y, c, i == s_sel ? COLOR_BAR : COLOR_BG, 1);
		if (v[0])
			UI_PrintString(v, (uint8_t)(124 - (int)len(v) * CHAR_W), (uint8_t)y, i == s_sel && s_num_n ? COLOR_WARN : COLOR_DIM,
			               i == s_sel ? COLOR_BAR : COLOR_BG, 1);
	}
	UI_PrintString("EXIT LOCKS", 34, 118, COLOR_DIM, COLOR_BG, 1);
}

static void draw_pin(void)
{
	char t[8];
	const char *ask = s_st == ST_NEWPIN ? "NEW PIN" : s_st == ST_AGAIN ? "PIN AGAIN" : "PIN";

	for (int i = 0; i < 4; i++)
		t[i] = i < s_in_n ? '*' : '_';
	t[4] = 0;
	line(ask, 30, 2, COLOR_TEXT, SLOT_SMALL);
	if (s_wait_ms) {
		static char w[12];
		char *o = Put(w, "WAIT ");
		o = APPS_PutInt(o, (int)((s_wait_ms + 999u) / 1000u));
		Put(o, " S");
		line(w, 60, 2, COLOR_WARN, SLOT_NAME);
	} else
		line(t, 56, 4, COLOR_ACCENT, SLOT_NAME);
	line(s_st == ST_PIN ? "EXIT BACK" : s_st == ST_NEWPIN ? "4 DIGITS" : "", 104, 1, COLOR_DIM, SLOT_NOTE);
}

/* typing a line: the system's typing service (ui/textentry.h), as on a phone */
static void draw_edit(void)
{
	char t[TEXT_MAX + 2u], m[12];

	TEXT_Line(&s_te, t, TEXT_MAX);
	Print(1, t, COLOR_ACCENT);
	Put(Put(m, "TYPING "), TEXT_ModeName(&s_te));
	Print(3, m, COLOR_DIM);
	Print(6, "# LETTERS/DIGITS", COLOR_TEXT);
	Print(7, "* DELETE", COLOR_TEXT);
	Print(8, "UP/DN  THE LETTER", COLOR_TEXT);
	Print(9, "MENU OK  EXIT CANCEL", COLOR_TEXT);
}

static void edit_end(void)
{
	if (s_st == ST_EDIT)
		TEXT_End();
}

/* the main screen: what to show now; true: it changed */
static bool look(void)
{
	char big[14] = "", small[2][TEXT_MAX + 1u] = { "", "" }, num[4];
	int ch = APP_Channel();

	if (s_none) {
		copy(big, "EMPTY", sizeof big);
		copy(small[0], "NO CHANNEL", sizeof small[0]);
	} else if (ch >= 0) {
		const char *name = APP_ChannelName();

		put3(num, ch + 1);
		if (s_rec.below == BELOW_NUMBER)
			Put(Put(small[0], "CH "), num);
		else if (s_rec.below == BELOW_TEXT) {
			copy(small[0], s_rec.text[0], sizeof small[0]);
			copy(small[1], s_rec.text[1], sizeof small[1]);
		}
		if (name && name[0] && name[0] != ' ')
			copy(big, name, sizeof big);
		else
			copy(big, num, sizeof big);
	}
	if (same(big, s_big) && same(small[0], s_small[0]) && same(small[1], s_small[1]))
		return false;
	copy(s_big, big, sizeof s_big);
	copy(s_small[0], small[0], sizeof s_small[0]);
	copy(s_small[1], small[1], sizeof s_small[1]);
	return true;
}

/* the name, and below it the number (small) or the owner's two lines (large if they fit), or nothing: then the name
 * a little lower */
static void draw_main(void)
{
	bool text = s_rec.below == BELOW_TEXT && !s_none;
	bool empty = !s_small[0][0] && !s_small[1][0];

	line(s_big, empty ? 40 : text ? 24 : 30, 4, COLOR_TEXT, SLOT_NAME);
	line(s_small[0], text ? 62 : 72, text ? 2 : 1, text ? COLOR_TEXT : COLOR_DIM, SLOT_SMALL);
	line(s_small[1], 80, 2, COLOR_TEXT, SLOT_SMALL2);
}

static void to_main(void)
{
	edit_end();
	s_st = ST_MAIN;
	s_in_n = 0;
	s_num_n = 0;
	s_big[0] = s_small[0][0] = s_small[1][0] = 0;
	s_state = -1;
	s_full = true;
	if (s_dirty)
		save();
}

static void enter(void)
{
	s_store = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, 1);
	read_pttid();
	s_id_ms = 0;
#if defined(MENU_FEATURE_REV) && MENU_FEATURE_REV >= 2
	s_heard = (const MenuFeature_t *)SYS_Feature(SYS_FEATURE_MENU, 2);
#endif
	s_dirty = false;
	s_wrong = 0;
	s_wait_ms = s_idle_ms = 0;
	s_look_ms = 0;
	s_sel = 0;
	s_save_ms = 0;
	if ((s_have = load())) {
		to_main();
		hold();
	} else {
		s_st = ST_NEWPIN;                /* the first time: the owner chooses a PIN before anything else */
		s_in_n = 0;
		s_full = true;
	}
}

static void leave(void)
{
	edit_end();
	s_st = ST_MAIN;
	if (s_dirty)
		save();
}

static bool pin_ok(void)
{
	for (int i = 0; i < 4; i++)
		if (s_in[i] != s_rec.pin[i])
			return false;
	return true;
}

/* a whole PIN typed */
static void pin_done(void)
{
	s_in_n = 0;
	if (s_st == ST_NEWPIN) {
		for (int i = 0; i < 4; i++)
			s_new[i] = s_in[i];
		s_st = ST_AGAIN;
	} else if (s_st == ST_AGAIN) {
		bool ok = true;
		for (int i = 0; i < 4; i++)
			ok = ok && s_new[i] == s_in[i];
		if (ok) {
			for (int i = 0; i < 4; i++)
				s_rec.pin[i] = s_new[i];
			s_have = true;
			save();
			s_st = ST_ADMIN;
			s_sel = 0;
		} else {
			RADIO_Beep(400, 200);
			s_st = ST_NEWPIN;
		}
	} else if (pin_ok()) {
		s_wrong = 0;
		s_st = ST_ADMIN;
		s_sel = 0;
	} else {
		RADIO_Beep(400, 200);
		if (++s_wrong >= 3) {
			s_wrong = 0;
			s_wait_ms = 60000u;
		}
	}
	s_full = true;
}

/* a channel number typed in the settings (1-based on the screen) */
static void num_set(void)
{
	int ch = s_num - 1;

	s_num_n = 0;
	if (ch < 0 || ch >= (int)CHANNEL_COUNT) {
		RADIO_Beep(400, 120);
		return;
	}
	if (s_sel == ROW_FIRST) {
		s_rec.first = (uint16_t)ch;
		if (s_rec.last < s_rec.first)
			s_rec.last = s_rec.first;
	} else {
		s_rec.last = (uint16_t)ch;
		if (s_rec.first > s_rec.last)
			s_rec.first = s_rec.last;
	}
	s_dirty = true;
}

static AppsResult_t admin_key(KEY_Code_t k, int d)
{
	if (d >= 0 && s_sel <= ROW_LAST) {
		s_num = s_num_n ? s_num * 10 + d : d;
		if (++s_num_n == 3)
			num_set();
	} else if (k == KEY_ACT_MENU && s_num_n)
		num_set();
	else if (k == KEY_ACT_EXIT && s_num_n)
		s_num_n = 0;
	else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		s_num_n = 0;
		s_sel = (s_sel + (k == KEY_ACT_UP ? NROWS - 1 : 1)) % NROWS;   /* UP is the row above */
	} else if (k == KEY_ACT_MENU) {
		if (s_sel == ROW_BELOW) {
			s_rec.below = (uint8_t)((s_rec.below + 1u) % BELOWS);
			s_dirty = true;
		} else if (s_sel == ROW_LINE1 || s_sel == ROW_LINE2) {
			s_line = s_sel - ROW_LINE1;
			copy(s_ebuf, s_rec.text[s_line], sizeof s_ebuf);
			TEXT_Start(&s_te, s_ebuf, TEXT_MAX, TEXT_FREE);
			s_st = ST_EDIT;
			s_full = true;
		} else if (s_sel == ROW_PIN) {
			s_st = ST_NEWPIN;
			s_in_n = 0;
			s_full = true;
		} else if (s_sel == ROW_ABOUT) {
			s_st = ST_ABOUT;
			s_page = 0;
			s_full = true;
		} else if (s_sel == ROW_MENU) {
			to_main();                   /* coming back from the radio's menu, it is locked */
			return APPS_EXIT;            /* the home app: the radio's menu; opened from APPS: back there */
		} else if (s_sel == ROW_LOCK)
			to_main();
	} else if (k == KEY_ACT_EXIT)
		to_main();
	return APPS_STAY;
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_draw = true;
	s_idle_ms = 0;
	switch (s_st) {
	case ST_MAIN:
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
			if (!step(APP_Channel(), k == KEY_ACT_UP ? 1 : -1))
				RADIO_Beep(400, 120);
		} else if (k == KEY_ACT_MENU) {
			s_st = ST_PIN;
			s_in_n = 0;
			s_full = true;
		}
		return APPS_STAY;                /* everything else does nothing: no EXIT, no VFO, no A/B */
	case ST_PIN:
	case ST_NEWPIN:
	case ST_AGAIN:
		if (k == KEY_ACT_EXIT) {
			if (s_in_n)
				s_in_n = 0;
			else if (s_st == ST_PIN)
				to_main();
			else if (s_st == ST_AGAIN)
				s_st = ST_NEWPIN;
			else if (s_have)             /* a new PIN given up: the settings again, the old PIN stays */
				s_st = ST_ADMIN, s_full = true;
		} else if (d >= 0 && !s_wait_ms) {
			s_in[s_in_n++] = (uint8_t)d;
			if (s_in_n == 4)
				pin_done();
		}
		return APPS_STAY;
	case ST_EDIT: {
		TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);
		if (r == TEXT_DONE) {
			copy(s_rec.text[s_line], s_ebuf, sizeof s_rec.text[s_line]);
			s_dirty = true;
		}
		if (r != TEXT_EDITING) {
			s_st = ST_ADMIN;             /* TEXT_Key ended the typing */
			s_full = true;
		}
		return APPS_STAY;
	}
	case ST_ABOUT:
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			s_page = (s_page + (k == KEY_ACT_UP ? ABOUT_PAGES - 1 : 1)) % ABOUT_PAGES;
		else if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU)
			s_st = ST_ADMIN, s_full = true;
		return APPS_STAY;
	default:
		return admin_key(k, d);
	}
}

static AppsResult_t tick(bool full)
{
	RadioState_t r = RADIO_State();
	int state = r == RADIO_TX ? 2 : r == RADIO_RX_OPEN ? 1 : 0;

	if (s_wait_ms) {
		uint32_t was = s_wait_ms;
		s_wait_ms = s_wait_ms > APP_TICK_MS ? s_wait_ms - APP_TICK_MS : 0;
		if (s_st == ST_PIN && (was + 999u) / 1000u != (s_wait_ms + 999u) / 1000u)
			s_draw = true;
	}
	if (s_st != ST_MAIN && s_have && (s_idle_ms += APP_TICK_MS) >= 60000u)
		to_main();                       /* the PIN or the settings left alone: locked again */
	if (s_dirty && s_st == ST_MAIN && (s_save_ms += APP_TICK_MS) >= 1000u) {
		s_save_ms = 0;
		save();                          /* a save refused (at most one in 5 s): tried again */
	}
	full = full || s_full;
	s_full = false;
	if (s_st == ST_ADMIN) {
		if (full)
			wipe("LOCKEE");
		if (full || s_draw)
			draw_admin();
		s_draw = false;
		return APPS_STAY;
	}
	if (s_st == ST_EDIT) {
		if (full)
			wipe(s_line ? "LINE 2" : "LINE 1");
		if (full || s_draw)
			draw_edit();
		s_draw = false;
		return APPS_STAY;
	}
	if (s_st == ST_ABOUT) {
		if (full || s_draw) {
			if (full)
				wipe("ABOUT");
			draw_about();
		}
		s_draw = false;
		return APPS_STAY;
	}
	if (s_st != ST_MAIN) {
		if (full)
			wipe("LOCKEE");
		if (full || s_draw)
			draw_pin();
		s_draw = false;
		return APPS_STAY;
	}
	if (full) {
		wipe("");
		s_big[0] = s_small[0][0] = s_small[1][0] = s_pttid[0] = 0;
		s_state = -1;
	}
	s_look_ms = (uint16_t)(s_look_ms + APP_TICK_MS);
	if (full || s_draw || s_look_ms >= 500u) {
		if (s_look_ms >= 500u) {
			s_look_ms = 0;
			hold();
			if ((s_id_ms = (uint16_t)(s_id_ms + 500u)) >= 5000u) {
				s_id_ms = 0;
				read_pttid();
			}
		}
		if (look() || full)
			draw_main();
		s_draw = false;
	}
	if (state != s_state) {
		s_state = state;
		line(state == 2 ? "SENDING" : state == 1 ? "RECEIVING" : "", 100, 2, state == 2 ? COLOR_WARN : COLOR_RX, SLOT_STATE);
	}
	{
		char id[22];
		pttid_text(id);                  /* every tick: the codes come in while it is heard */
		if (!same(id, s_pttid)) {
			copy(s_pttid, id, sizeof s_pttid);
			line(s_pttid, 119, 1, id[0] == 'T' ? COLOR_WARN : COLOR_INFO, SLOT_PTTID);
		}
	}
	return APPS_STAY;
}

static bool own_rx(void) { return true; }          /* dual watch waits, and a call does not cover it */

USER_APP_FULL("LOCKEE", enter, key, tick, leave, false, true,
              "UP/DN  CHANNEL\nPTT  TRANSMIT\nKNOB  VOLUME\nHOLD *  KEY LOCK\nMENU  OWNER PIN\n\nSETTINGS:\nUP/DN  ROW\n0-9  CHANNEL NUMBER\nMENU  CHANGE\nEXIT  LOCK",
              own_rx);
