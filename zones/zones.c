/* ZONES: the selected side's zone, from the MMZ1 table Codeplug Studio writes at external 0xC000.
 *
 * The system keeps each side's zone (SYS_FEATURE_ZONE, get and set). This app reads the table itself, with the
 * same rules as the system's ZONES_Check, lists the zones that have a filled channel, and sets the selected side
 * only. The title names that side. No key changes side. Nothing here writes the flash: set saves through the system.
 *
 * Screen 1: ALL CHANNELS, then each zone ("3 HILLS 12"), nine rows. UP/DOWN move, 0-9 jump (two digits for 10-24),
 * MENU sets the zone and leaves, V/M opens screen 2, EXIT leaves with nothing changed. The bottom row is the key help
 * (MENU and EXIT), or a notice while there is one (a number being typed, the side on VFO). Numbers have two digits.
 * Screen 2: that zone's filled channels ("012 CITY RPTR", or the frequency when the channel has no name). MENU sets
 * the zone and leaves on that channel. EXIT goes back to the list.
 * A side that is on VFO is not set: MENU says so. A table the system has not taken makes set return false. */
#include <stddef.h>
#include "app/userapp.h"
#include "driver/extflash.h"

#define APP_VERSION "2.1"

#define SLOTS   999u
#define MAXZ    24u
#define NAMES   0x200u
#define MAPS    0x400u
#define ROWS    9                           /* the list: rows 0-8; row 9 the key help, or a notice */

enum { T_NO = 0, T_NONE, T_BAD, T_OK, T_REFUSED };
enum { P_READ = 0, P_LIST, P_CHANS };

static const ZoneFeature_t *s_z;
static uint8_t  s_state, s_phase;
static uint8_t  s_n;
static uint16_t s_live[MAXZ];
static uint8_t  s_liveset[125];
static uint16_t s_slot;
static uint8_t  s_row[MAXZ + 1];
static uint8_t  s_rows, s_sel, s_top;
static char     s_side;                     /* 'A' or 'B': the selected side when the app opened */
static uint8_t  s_typed;
static uint32_t s_typed_at;
static bool     s_changed, s_clear;
static bool     s_vfo;
static uint32_t s_vfo_at;
static uint8_t  s_map[125];                 /* screen 2: this zone's filled members */
static uint8_t  s_czone;
static int      s_csel, s_ctop;
static uint8_t  s_cdig;
static int      s_cnum;

/* ------------------------------------------------------------------------------------------ the table */
static uint16_t crc16(uint16_t crc, const uint8_t *p, unsigned n)
{
	while (n--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
	}
	return crc;
}

static unsigned ones(const uint8_t *p, unsigned n)
{
	unsigned k = 0;

	while (n--)
		for (uint8_t v = *p++; v; v &= (uint8_t)(v - 1))
			k++;
	return k;
}

static bool all_ff(const uint8_t *p, unsigned n)
{
	while (n--)
		if (*p++ != 0xFF)
			return false;
	return true;
}

/* a name's 12 bytes: 1 to 12 characters 0x20-0x7E, then only 00. Bytes 12-15 of the record are not checked. */
static bool name_ok(const uint8_t *p)
{
	unsigned n = 0;

	while (n < 12 && p[n] >= 0x20 && p[n] <= 0x7E)
		n++;
	if (!n)
		return false;
	for (unsigned i = n; i < 12; i++)
		if (p[i])
			return false;
	return true;
}

/* ZONES_Check's rules (store/zones.c): magic, version, count, byte 6, slot count 999, names, bitmap pad, CRC.
 * Byte 7 and bytes 10-61 are not checked. All FF is no table; a count of 0 that passes is no zones. */
static unsigned check_table(void)
{
	uint8_t b[64];
	uint16_t crc, want;
	unsigned count;

	EXTFLASH_Read(0xC000u, b, 64);
	if (all_ff(b, 64))
		return T_NONE;
	count = b[5];
	if (b[0] != 'M' || b[1] != 'M' || b[2] != 'Z' || b[3] != '1' || b[4] != 1 || count > MAXZ || b[6]
	    || (unsigned)(b[8] | b[9] << 8) != SLOTS)
		return T_BAD;
	want = (uint16_t)(b[62] | b[63] << 8);
	crc = crc16(0, b, 62);
	for (unsigned z = 0; z < count; z++) {
		EXTFLASH_Read(0xC000u + NAMES + 16u * z, b, 16);
		if (!name_ok(b))
			return T_BAD;
		crc = crc16(crc, b, 16);
	}
	for (unsigned z = 0; z < count; z++)
		for (unsigned at = 0; at < 128u; at += 64u) {
			EXTFLASH_Read(0xC000u + MAPS + 128u * z + at, b, 64);
			if (at && ((b[60] & 0x80u) || b[61] || b[62] || b[63]))
				return T_BAD;
			crc = crc16(crc, b, 64);
		}
	if (crc != want)
		return T_BAD;
	s_n = (uint8_t)count;
	return count ? T_OK : T_NO;
}

static bool members(unsigned i, uint8_t m[125])
{
	uint8_t b[64];

	EXTFLASH_Read(0xC000u + MAPS + 128u * i, b, 64);
	for (unsigned k = 0; k < 64; k++)
		m[k] = b[k];
	EXTFLASH_Read(0xC000u + MAPS + 128u * i + 64u, b, 64);
	for (unsigned k = 0; k < 61; k++)
		m[64 + k] = b[k];
	return true;
}

/* ------------------------------------------------------------------------------------------ the channels */
static void read_live(void)
{
	for (unsigned k = 0; k < 64 && s_slot < SLOTS; k++, s_slot++) {
		Channel_t c;

		if (CHANNEL_Load((uint16_t)s_slot, &c))
			s_liveset[s_slot >> 3] |= (uint8_t)(1u << (s_slot & 7));
	}
	if (s_slot < SLOTS)
		return;
	for (unsigned i = 0; i < s_n; i++) {
		uint8_t m[125];

		s_live[i] = 0;
		if (!members(i, m))
			continue;
		for (unsigned j = 0; j < 125; j++)
			m[j] &= s_liveset[j];
		s_live[i] = (uint16_t)ones(m, 125);
	}
}

static unsigned side_i(void) { return s_side == 'B' ? 1u : 0u; }

static char *name_of(unsigned zone, char *b)
{
	uint8_t r[16];
	unsigned i = 0;

	if (!zone)
		return Put(b, "ALL CHANNELS");
	EXTFLASH_Read(0xC000u + NAMES + 16u * (zone - 1u), r, 16);
	for (; i < 12 && r[i]; i++)
		b[i] = (char)r[i];
	b[i] = 0;
	return b + i;
}

static void build_rows(void)
{
	s_rows = 1;
	s_row[0] = 0;
	for (unsigned i = 0; i < s_n; i++)
		if (s_live[i])
			s_row[s_rows++] = (uint8_t)(i + 1);
}

static int find_row(unsigned zone)
{
	for (unsigned r = 0; r < s_rows; r++)
		if (s_row[r] == zone)
			return (int)r;
	return -1;
}

static void follow(void)
{
	if (s_sel < s_top)
		s_top = s_sel;
	if (s_sel >= s_top + ROWS)
		s_top = (uint8_t)(s_sel - ROWS + 1);
}

static void go_to(unsigned zone)
{
	int r = find_row(zone);

	if (r >= 0) {
		s_sel = (uint8_t)r;
		follow();
	}
}

static void side_title(char *b)
{
	Put(Put(b, "SIDE "), s_side == 'B' ? "B ZONE" : "A ZONE");
}

/* "* 3 HILLS          12": the side's zone marked, the filled count at the right */
static void row_text(char *b, unsigned zone, unsigned cur)
{
	char *p = b;

	*p++ = zone == cur ? '*' : ' ';
	*p++ = ' ';
	*p++ = (char)('0' + zone / 10);       /* two digits, as the menu's and the channels' numbers */
	*p++ = (char)('0' + zone % 10);
	*p++ = ' ';
	p = name_of(zone, p);
	if (!zone)
		return;
	while (p < b + 18)
		*p++ = ' ';
	{
		unsigned n = s_live[zone - 1];

		*p++ = n > 99 ? (char)('0' + n / 100) : ' ';
		*p++ = n > 9 ? (char)('0' + n / 10 % 10) : ' ';
		*p++ = (char)('0' + n % 10);
	}
	*p = 0;
}

static void draw_list(bool full)
{
	char b[24], title[16];
	unsigned cur = s_z->get(side_i());

	side_title(title);
	if (full)
		Clear(title, "");
	for (unsigned r = 0; r < ROWS; r++) {
		unsigned i = s_top + r;

		if (i >= s_rows) {
			Print((int)r, "", COLOR_TEXT);
			continue;
		}
		row_text(b, s_row[i], cur);
		if (i == s_sel)
			UI_PrintPadded(b, 2, (uint8_t)(16 + 11 * r), COLOR_TEXT, COLOR_ACCENT, 21);
		else
			Print((int)r, b, s_row[i] == cur ? COLOR_RX : COLOR_TEXT);
	}
	if (s_typed) {
		char *p = Put(b, "GO TO ");
		p = PutInt(p, s_typed);
		Put(p, "_");
	} else if (s_vfo) {
		Put(Put(b, "SIDE "), s_side == 'B' ? "B IS ON VFO" : "A IS ON VFO");
	} else
		b[0] = 0;
	Print(9, b[0] ? b : "MENU ENTER  EXIT BACK", s_vfo ? COLOR_WARN : b[0] ? COLOR_TEXT : COLOR_DIM);
}

static void message(const char *a, const char *b, const char *c, const char *d)
{
	char title[16];

	side_title(title);
	Clear(s_z ? title : "ZONES", "");
	Print(2, a, COLOR_TEXT);
	Print(4, b, COLOR_DIM);
	Print(5, c, COLOR_DIM);
	Print(6, d, COLOR_DIM);
}

static void draw_state(void)
{
	if (!s_z)
		message("NO ZONE SUPPORT", "IN THIS SYSTEM", "", "");
	else if (!gAppsFlashOk)
		message("NO FLASH", "", "", "");
	else if (s_state == T_BAD)
		message("ZONE TABLE IS BAD", "WRITE IT AGAIN", "", "");
	else if (s_state == T_REFUSED)
		message("THE RADIO HAS NOT", "TAKEN THIS TABLE", "RESTART IT", "");
	else if (s_phase == P_READ)
		message("READING CHANNELS", "", "", "");
	else
		message("NO ZONES", "WRITE ZONES WITH THE", "CPS OR CODEPLUG", "STUDIO");
}

/* ------------------------------------------------------------------------------------------ a zone's channels */
static bool map_on(unsigned n) { return n < SLOTS && (s_map[n >> 3] >> (n & 7) & 1u); }

static int next_ch(int n, int dir)
{
	if (n < 0 && dir < 0)
		n = 0;
	for (unsigned k = 1; k <= SLOTS; k++) {
		int m = (n + dir * (int)k) % (int)SLOTS;
		if (m < 0)
			m += (int)SLOTS;
		if (map_on((unsigned)m))
			return m;
	}
	return -1;
}

static void follow_ch(void)
{
	int n = s_ctop, k = 0;

	if (s_ctop < 0 || s_csel < s_ctop) {
		s_ctop = s_csel;
		return;
	}
	while (n >= 0 && n != s_csel && k < ROWS - 1) {
		int nx = next_ch(n, +1);
		if (nx < 0 || nx <= n)
			break;
		n = nx;
		k++;
	}
	if (n != s_csel) {
		int t = s_csel;
		for (int i = 0; i < ROWS - 1; i++) {
			int p = next_ch(t, -1);
			if (p < 0 || p >= t)
				break;
			t = p;
		}
		s_ctop = t;
	}
}

static bool open_chans(unsigned zone)
{
	uint8_t m[125];
	int cur, first;

	if (!zone)
		return false;
	members(zone - 1u, m);
	for (unsigned j = 0; j < 125; j++)
		s_map[j] = (uint8_t)(m[j] & s_liveset[j]);
	first = next_ch(-1, +1);
	if (first < 0)
		return false;
	cur = APP_Channel();
	s_czone = (uint8_t)zone;
	s_csel = cur >= 0 && map_on((unsigned)cur) ? cur : first;
	s_ctop = -1;
	follow_ch();
	s_cdig = 0;
	s_phase = P_CHANS;
	s_changed = s_clear = true;
	return true;
}

static void ch_text(char *b, unsigned n, const Channel_t *c)
{
	char *p = b;
	unsigned k = n + 1u;

	*p++ = (char)('0' + k / 100u);
	*p++ = (char)('0' + k / 10u % 10u);
	*p++ = (char)('0' + k % 10u);
	*p++ = ' ';
	if (c->name[0]) {
		for (int i = 0; i < 12 && c->name[i]; i++)
			*p++ = c->name[i];
		*p = 0;
	} else
		APPS_FormatMhz(p, c->rx);
}

static void draw_chans(bool full)
{
	char b[24], title[16];
	int n = s_ctop;

	name_of(s_czone, title);
	if (full)
		Clear(title, "");
	for (unsigned r = 0; r < ROWS; r++) {
		Channel_t c;

		if (n < 0 || !CHANNEL_Load((uint16_t)n, &c)) {
			Print((int)r, "", COLOR_TEXT);
			n = -1;
			continue;
		}
		ch_text(b, (unsigned)n, &c);
		if (n == s_csel)
			UI_PrintPadded(b, 2, (uint8_t)(16 + 11 * r), COLOR_TEXT, COLOR_ACCENT, 21);
		else
			Print((int)r, b, COLOR_TEXT);
		{
			int nx = next_ch(n, +1);
			n = nx > n ? nx : -1;
		}
	}
	if (s_cdig) {
		char *p = Put(b, "GO TO ");
		p = PutInt(p, s_cnum);
		Put(p, "_");
	} else if (s_vfo)
		Put(Put(b, "SIDE "), s_side == 'B' ? "B IS ON VFO" : "A IS ON VFO");
	else
		b[0] = 0;
	Print(9, b[0] ? b : "MENU ENTER  EXIT BACK", s_vfo ? COLOR_WARN : b[0] ? COLOR_TEXT : COLOR_DIM);
}

/* MENU. On VFO, say so and set nothing. set false: the radio has not taken the table. */
static AppsResult_t pick(unsigned zone, int channel)
{
	if (!APP_ChannelMode()) {
		s_vfo = true;
		s_vfo_at = gAppsUptimeMs;
		s_changed = true;
		return APPS_STAY;
	}
	if (!s_z->set(zone)) {
		s_state = T_REFUSED;
		s_phase = P_LIST;
		s_clear = true;
		return APPS_STAY;
	}
	if (channel >= 0) {
		gAppsChannel = channel;
		return APPS_CHANNEL;
	}
	return APPS_EXIT;
}

/* ------------------------------------------------------------------------------------------ the app */
static void enter(void)
{
	const ZoneFeature_t *f = (const ZoneFeature_t *)SYS_Feature(SYS_FEATURE_ZONE, ZONE_FEATURE_REV);

	s_z = f && f->size >= sizeof(ZoneFeature_t) ? f : 0;
	s_phase = P_READ;
	s_slot = 0;
	s_typed = 0;
	s_cdig = 0;
	s_sel = s_top = 0;
	s_rows = 0;
	s_vfo = false;
	s_changed = s_clear = true;
	s_side = APP_Side();
	memset(s_liveset, 0, sizeof s_liveset);
	if (!s_z || !gAppsFlashOk)
		return;
	s_state = (uint8_t)check_table();
	if (s_state != T_OK)
		s_phase = P_LIST;
}

static void leave(void) {}

static void ready(void)
{
	int r;

	build_rows();
	r = find_row(s_z->get(side_i()));
	s_sel = (uint8_t)(r < 0 ? 0 : r);
	follow();
	s_phase = P_LIST;
	s_changed = s_clear = true;
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (s_vfo && k != KEY_ACT_EXIT) {
		s_vfo = false;
		s_changed = true;
	}
	if (k == KEY_ACT_EXIT) {
		if (s_phase == P_CHANS && s_state == T_OK) {
			s_phase = P_LIST;
			s_cdig = 0;
			s_changed = s_clear = true;
			return APPS_STAY;
		}
		return APPS_EXIT;
	}
	if (!s_z || !gAppsFlashOk || s_state != T_OK || s_phase == P_READ)
		return APPS_STAY;
	if (s_phase == P_CHANS) {
		if (d >= 0) {
			s_cnum = s_cdig ? s_cnum * 10 + d : d;
			if (++s_cdig == 3) {
				s_cdig = 0;
				if (s_cnum >= 1 && s_cnum <= (int)SLOTS && map_on((unsigned)s_cnum - 1u)) {
					s_csel = s_cnum - 1;
					follow_ch();
				}
			}
		} else if (k == KEY_ACT_MENU) {
			return pick(s_czone, s_csel);
		} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
			int n = next_ch(s_csel, k == KEY_ACT_UP ? -1 : +1);
			if (n >= 0) {
				s_csel = n;
				follow_ch();
			}
		}
		s_changed = true;
		return APPS_STAY;
	}
	if (d >= 0) {
		if (s_typed) {
			go_to(s_typed * 10u + (unsigned)d);
			s_typed = 0;
		} else if ((d == 1 || d == 2) && s_rows && s_row[s_rows - 1] >= d * 10) {
			s_typed = (uint8_t)d;
			s_typed_at = gAppsUptimeMs;
		} else
			go_to((unsigned)d);
	} else if (k == KEY_ACT_MENU) {
		return pick(s_row[s_sel], -1);
	} else if (k == KEY_ACT_VM) {
		open_chans(s_row[s_sel]);
	} else if (k == KEY_ACT_UP) {
		s_sel = s_sel ? (uint8_t)(s_sel - 1) : (uint8_t)(s_rows - 1);
		follow();
	} else if (k == KEY_ACT_DOWN) {
		s_sel = s_sel + 1 < s_rows ? (uint8_t)(s_sel + 1) : 0;
		follow();
	}
	s_changed = true;
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	full = full || s_clear;
	if (!s_z || !gAppsFlashOk || (s_state != T_OK && s_state != T_REFUSED)) {
		if (full)
			draw_state();
		s_clear = false;
		return APPS_STAY;
	}
	if (s_state == T_REFUSED) {
		if (full)
			draw_state();
		s_clear = false;
		return APPS_STAY;
	}
	if (s_phase == P_READ) {
		read_live();
		if (s_slot >= SLOTS)
			ready();
		else if (full)
			draw_state();
		s_clear = s_phase == P_READ ? false : s_clear;
		full = s_phase == P_LIST;
	}
	if (s_phase == P_READ)
		return APPS_STAY;
	if (s_typed && gAppsUptimeMs - s_typed_at > 1500u) {
		go_to(s_typed);
		s_typed = 0;
		s_changed = true;
	}
	if (s_vfo && gAppsUptimeMs - s_vfo_at > 2000u) {
		s_vfo = false;
		s_changed = true;
	}
	if (full || s_changed) {
		if (s_phase == P_CHANS)
			draw_chans(full);
		else
			draw_list(full);
		s_clear = s_changed = false;
	}
	return APPS_STAY;
}

USER_APP("ZONES", enter, key, tick, leave,
	"UP/DN   MOVE\n0-9     GO TO\nV/M     ITS CHANNELS\nMENU    USE THE ZONE\nEXIT    LEAVE");
