/* ZONES: puts each side of the radio in a zone, a named group of channels that Codeplug Studio writes (the table the
 * MM9PDY firmware reads too, docs/ZONES-FORMAT.md in Open-UV5R-Mini). UP and DOWN on the main screen, the next
 * channel and the channel scan then stay inside the side's zone.
 *
 * The system keeps each side's zone and does the stepping (SYS_FEATURE_ZONE). This app checks the table on the
 * external flash with every rule of the format, tells the system which table it checked (the stamp: the table's CRC
 * field and the scan block's), lists the zones that have a live channel, and puts a side in the one that is picked.
 * Until it has done that for a table, both sides stay in ALL CHANNELS.
 *
 * Keys: UP/DOWN move, 1-9 and 0 go to a zone (two digits for 10 to 24), A/B the side the list sets, MENU puts the
 * side in the zone and goes to the main screen, EXIT leaves with nothing changed. Written for this project; it
 * reads the table and the channels only through the system's feature table and never writes the flash itself. */
#include <stddef.h>
#include "app/userapp.h"

#define APP_VERSION "1.0"

#define ZONES_SYSTEM "1.0.23"               /* the oldest system with the zone feature table */
#define SLOTS        999u                   /* channels */
#define MAXZ         24u                    /* zones in a table */
#define NAMES        0x200u                 /* 24 name records of 16 bytes */
#define MAPS         0x400u                 /* 24 member bitmaps of 128 bytes */
#define STREAM_LEN   576u                   /* the scan-set stream: 0x40-0x1FF then 0x380-0x3FF */
#define SETS_HEAD    22u
#define SETS_MAX     554u                   /* data bytes: 4,432 member bits */
#define ROWS         6                      /* zones shown at once */

enum { T_NO = 0, T_NONE, T_BAD, T_OK };      /* what is at 0xC000 */
enum { P_READ = 0, P_READY };                /* reading the channels, then the list */

static const ZoneFeature_t *s_z;
static uint8_t  s_state, s_phase;
static uint8_t  s_n;                         /* zones in the table */
static uint16_t s_pop[MAXZ];                 /* member bits as written, live or not */
static uint16_t s_live[MAXZ];                /* members that are filled channels */
static uint16_t s_scan[MAXZ];                /* the scan value of each zone */
static uint32_t s_stamp;
static uint8_t  s_liveset[125];              /* bit n: channel slot n is filled */
static uint16_t s_slot;                      /* the next slot to look at */
static uint8_t  s_row[MAXZ + 1];             /* the list: zone numbers, 0 is ALL CHANNELS */
static uint8_t  s_rows;
static uint8_t  s_sel, s_top, s_side;
static uint8_t  s_typed;                     /* the first digit of a two-digit jump, 0 when none */
static uint32_t s_typed_at;
static bool     s_changed, s_clear;          /* the list has to be drawn again; the whole screen */

/* ------------------------------------------------------------------------------------------ checking the table */
static uint16_t crc16(uint16_t c, const uint8_t *p, unsigned n)
{
	while (n--) {
		c = (uint16_t)(c ^ (uint16_t)(*p++ << 8));
		for (int i = 0; i < 8; i++)
			c = (uint16_t)((c & 0x8000u) ? (((unsigned)c << 1) ^ 0x1021u) : ((unsigned)c << 1));
	}
	return c;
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

/* zone i's 125 member bytes */
static bool members(unsigned i, uint8_t m[125])
{
	return s_z->read((uint16_t)(MAPS + 128u * i), m, 64) && s_z->read((uint16_t)(MAPS + 128u * i + 64u), m + 64, 61);
}

/* a name record's 12 bytes: 1 to 12 characters 0x20-0x7E, then only 00 */
static bool name_ok(const uint8_t *r)
{
	unsigned i = 0;

	while (i < 12 && r[i] >= 0x20 && r[i] <= 0x7E)
		i++;
	if (!i)
		return false;
	for (unsigned j = i; j < 12; j++)
		if (r[j])
			return false;
	return true;
}

/* the stream's bytes from offset o: it is in two pieces of the sector */
static bool sread(unsigned o, uint8_t *b, unsigned len)
{
	while (len) {
		unsigned a = o < 448u ? 0x40u + o : 0x380u + o - 448u;
		unsigned k = o < 448u ? 448u - o : STREAM_LEN - o;

		if (o >= STREAM_LEN)
			return false;
		if (k > len)
			k = len;
		if (!s_z->read((uint16_t)a, b, (uint16_t)k))
			return false;
		o += k;
		b += k;
		len -= k;
	}
	return true;
}

/* The table, with every reader rule of the format; the member counts, the scan values stay for the list. */
static unsigned check_table(uint16_t *crc_out)
{
	uint8_t h[64], b[64];
	uint16_t crc;
	unsigned n;

	if (!s_z->read(0, h, 64) || all_ff(h, 64))
		return T_NONE;
	n = h[5];
	if (h[0] != 'M' || h[1] != 'M' || h[2] != 'Z' || h[3] != '1' || h[4] != 1 || h[6] || h[7] || n > MAXZ
	    || (h[8] | h[9] << 8) != (int)SLOTS)
		return T_BAD;
	for (unsigned i = 10; i < 62; i++)
		if (h[i])
			return T_BAD;
	crc = crc16(0, h, 62);
	for (unsigned i = 0; i < n; i++) {
		uint8_t r[16];

		if (!s_z->read((uint16_t)(NAMES + 16u * i), r, 16) || !name_ok(r))
			return T_BAD;
		crc = crc16(crc, r, 16);
	}
	for (unsigned i = 0; i < n; i++) {
		unsigned pop = 0;

		for (unsigned half = 0; half < 2; half++) {
			if (!s_z->read((uint16_t)(MAPS + 128u * i + 64u * half), b, 64))
				return T_BAD;
			if (half && ((b[60] & 0x80u) || b[61] || b[62] || b[63]))   /* slot 999 and bytes 125-127 are 00 */
				return T_BAD;
			pop += ones(b, half ? 61 : 64);
			crc = crc16(crc, b, 64);
		}
		s_pop[i] = (uint16_t)pop;
	}
	if ((h[62] | h[63] << 8) != crc)
		return T_BAD;
	s_n = (uint8_t)n;
	*crc_out = crc;
	return T_OK;
}

/* The scan block (MMZS), read only after the table passed. false: no scan sets, every zone has ZONE_SCAN_NONE. */
static bool check_sets(uint16_t table_crc)
{
	uint8_t h[SETS_HEAD], b[64];
	uint16_t crc, gen = table_crc == 0 ? 1u : table_crc == 0xFFFFu ? 0xFFFEu : table_crc;
	unsigned len, bits = 0, left = 0, off = 0;
	uint8_t last = 0;

	if (!sread(0, h, SETS_HEAD) || h[0] != 'M' || h[1] != 'M' || h[2] != 'Z' || h[3] != 'S')
		return false;
	len = h[10] | h[11] << 8;
	if (h[4] != 1 || h[5] != s_n || h[6] || h[7] || h[12] || h[13] || (h[8] | h[9] << 8) != gen || len > SETS_MAX)
		return false;
	for (unsigned i = 0; i < MAXZ; i++) {
		unsigned k = h[16 + (i >> 2)] >> (2 * (i & 3)) & 3u;

		if (k > 1 || (i >= s_n && k))
			return false;
		if (k) {
			s_scan[i] = (uint16_t)off;
			off += s_pop[i];
			bits += s_pop[i];
		} else
			s_scan[i] = ZONE_SCAN_ALL;
	}
	if (len != (bits + 7) / 8)
		return false;
	crc = crc16(crc16(0, h, 14), h + 16, SETS_HEAD - 16);
	for (unsigned at = 0; at < len; at += left) {
		left = len - at < 64 ? len - at : 64;
		if (!sread(SETS_HEAD + at, b, left))
			return false;
		crc = crc16(crc, b, left);
		last = b[left - 1];
	}
	if ((bits & 7) && (last >> (bits & 7)))
		return false;
	return (h[14] | h[15] << 8) == crc;
}

/* the table and what it says; s_state, s_n, s_pop, s_scan and s_stamp */
static void read_table(void)
{
	uint16_t crc = 0;
	uint8_t f[2];
	bool sets;

	for (unsigned i = 0; i < MAXZ; i++)
		s_scan[i] = ZONE_SCAN_NONE;
	s_state = (uint8_t)check_table(&crc);
	s_stamp = 0;
	if (s_state != T_OK)
		return;
	sets = check_sets(crc);
	if (!sets)
		for (unsigned i = 0; i < MAXZ; i++)
			s_scan[i] = ZONE_SCAN_NONE;
	/* the stamp is the two CRC fields as they are on the flash: 0xC03E, and the scan block's at 0xC04E */
	s_stamp = crc;
	if (s_z->read(0x4E, f, 2))
		s_stamp |= (uint32_t)(f[0] | f[1] << 8) << 16;
	if (!s_n)
		s_state = T_NO;
}

/* ------------------------------------------------------------------------------------------ the channels */
static bool is_live(unsigned n) { return n < SLOTS && (s_liveset[n >> 3] >> (n & 7) & 1u); }

/* 64 slots a tick: the loads are flash reads and a tick has to be short */
static void read_live(void)
{
	for (unsigned k = 0; k < 64 && s_slot < SLOTS; k++, s_slot++) {
		Channel_t c;

		if (s_z->load(s_slot, &c))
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

static bool member(unsigned zone_index, unsigned n)
{
	uint8_t b;

	return n < SLOTS && s_z->read((uint16_t)(MAPS + 128u * zone_index + (n >> 3)), &b, 1) && (b >> (n & 7) & 1u);
}

/* The channel a pick of zone (1-24) stands on: the current one if it is a live member, else the first live member. */
static int stand_on(unsigned zone, int cur)
{
	uint8_t m[125];

	if (cur >= 0 && is_live((unsigned)cur) && member(zone - 1, (unsigned)cur))
		return cur;
	if (!members(zone - 1, m))
		return -1;
	for (unsigned n = 0; n < SLOTS; n++)
		if ((m[n >> 3] >> (n & 7) & 1u) && is_live(n))
			return (int)n;
	return -1;
}

/* ------------------------------------------------------------------------------------------ the list */
static char *name_of(unsigned zone, char *b)
{
	uint8_t r[16];
	unsigned i = 0;

	if (!zone)
		return Put(b, "ALL CHANNELS");
	if (!s_z->read((uint16_t)(NAMES + 16u * (zone - 1)), r, 16))
		r[0] = 0;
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

/* the row of a zone number in the list, -1 when it is not offered */
static int find_row(unsigned zone)
{
	for (unsigned r = 0; r < s_rows; r++)
		if (s_row[r] == zone)
			return (int)r;
	return -1;
}

/* which row is shown: s_sel stays in view */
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

/* a row: "* 1 HILLS         12", the side's zone marked, the count of live channels at the right */
static void row_text(char *b, unsigned zone, unsigned cur)
{
	char *p = b;

	*p++ = zone == cur ? '*' : ' ';
	*p++ = ' ';
	if (!zone) {
		name_of(0, p);
		return;
	}
	if (zone > 9)
		*p++ = (char)('0' + zone / 10);
	*p++ = (char)('0' + zone % 10);
	*p++ = ' ';
	p = name_of(zone, p);
	while (p < b + 18)
		*p++ = ' ';
	*p++ = s_live[zone - 1] > 99 ? (char)('0' + s_live[zone - 1] / 100) : ' ';
	*p++ = s_live[zone - 1] > 9 ? (char)('0' + s_live[zone - 1] / 10 % 10) : ' ';
	*p++ = (char)('0' + s_live[zone - 1] % 10);
	*p = 0;
}

static void draw(bool full)
{
	char b[24], side[2] = { (char)('A' + s_side), 0 };
	uint32_t stamp;
	unsigned cur = s_z->get(s_side, &stamp), other = s_z->get((uint8_t)(1 - s_side), &stamp);
	char *p;

	if (full)
		Clear("ZONES", side);
	else
		UI_TitleRight(side, COLOR_DIM);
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
		p = Put(b, "GO TO ");
		p = PutInt(p, s_typed);
		Put(p, "_");
	} else {
		p = Put(b, s_side ? "A: " : "B: ");
		name_of(other, p);
	}
	Print(7, b, s_typed ? COLOR_WARN : COLOR_DIM);
	Print(8, "MENU USE  UP/DN MOVE", COLOR_DIM);
	Print(9, "A/B SIDE  EXIT BACK", COLOR_DIM);
}

static void message(const char *a, const char *b, const char *c)
{
	Clear("ZONES", "");
	Print(3, a, COLOR_TEXT);
	Print(5, b, COLOR_DIM);
	Print(6, c, COLOR_DIM);
}

/* ------------------------------------------------------------------------------------------ the app */
/* Without a table this app accepts, a zone the system still holds goes back to ALL CHANNELS (possible only after a
 * write that was cut off and left the CRC fields as they were). With a table it has not seen before (the stamp saved
 * is another), each side goes once to the first zone that holds its channel, so the first opening makes sense of it. */
static void settle(void)
{
	uint32_t saved = 0;

	if (s_state != T_OK) {
		if (s_z->get(0, &saved) || s_z->get(1, &saved)) {
			uint32_t now = 0;
			uint8_t f[2], g[2];

			if (s_z->read(0x3E, f, 2) && s_z->read(0x4E, g, 2))
				now = (uint32_t)(f[0] | f[1] << 8) | (uint32_t)(g[0] | g[1] << 8) << 16;
			s_z->set(0, 0, ZONE_SCAN_NONE, now);
			s_z->set(1, 0, ZONE_SCAN_NONE, now);
		}
		return;
	}
	s_z->get(0, &saved);
	if (saved == s_stamp)
		return;
	for (uint8_t side = 0; side < 2; side++) {
		int c = s_z->channel(side);
		unsigned zone = 0;

		for (unsigned i = 0; c >= 0 && i < s_n && !zone; i++)
			if (s_live[i] && member(i, (unsigned)c))
				zone = i + 1;
		s_z->set(side, (uint8_t)zone, zone ? s_scan[zone - 1] : ZONE_SCAN_NONE, s_stamp);
	}
}

static void enter(void)
{
	const ZoneFeature_t *f = (const ZoneFeature_t *)SYS_Feature(SYS_FEATURE_ZONE, ZONE_FEATURE_REV);

	s_z = f && f->size >= offsetof(ZoneFeature_t, set) + sizeof f->set ? f : 0;
	s_phase = P_READ;
	s_slot = 0;
	s_typed = 0;
	s_sel = s_top = 0;
	s_rows = 0;
	s_changed = s_clear = true;
	memset(s_liveset, 0, sizeof s_liveset);
	if (!s_z || !gAppsFlashOk)
		return;
	s_side = s_z->side() == 'B';
	read_table();
	if (s_state != T_OK) {
		settle();
		s_phase = P_READY;
	}
}

static void leave(void) {}

/* the channels are read: settle the sides, list the zones, stand the cursor on the side's zone */
static void ready(void)
{
	uint32_t stamp;
	int r;

	settle();
	build_rows();
	r = find_row(s_z->get(s_side, &stamp));
	s_sel = (uint8_t)(r < 0 ? 0 : r);
	follow();
	s_phase = P_READY;
	s_changed = s_clear = true;
}

/* MENU: the side into the zone under the cursor, the note on the main screen, and where to go */
static AppsResult_t pick(void)
{
	unsigned zone = s_row[s_sel];
	bool saved = s_z->set(s_side, (uint8_t)zone, zone ? s_scan[zone - 1] : ZONE_SCAN_NONE, s_stamp);
	bool mine = s_side == (s_z->side() == 'B');
	int cur = s_z->channel(s_side), to;
	char b[24], *p;

	p = Put(Put(Put(b, "ZONE "), s_side ? "B" : "A"), ": ");
	if (saved)
		name_of(zone, p);
	else
		Put(p, "NOT SAVED");
	APP_ModeSay(b, saved ? COLOR_INFO : COLOR_WARN);
	if (!mine)
		return APPS_EXIT;                       /* the other side moves into its zone at its next step */
	to = zone ? stand_on(zone, cur) : cur;
	if (to < 0)
		return APPS_EXIT;                       /* ALL CHANNELS in VFO mode stays in VFO mode */
	gAppsChannel = to;
	return APPS_CHANNEL;
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (!s_z || s_phase != P_READY || s_state != T_OK)
		return APPS_STAY;
	if (d >= 0) {
		if (s_typed) {
			go_to(s_typed * 10u + (unsigned)d);
			s_typed = 0;
		} else if ((d == 1 || d == 2) && s_row[s_rows - 1] >= d * 10) {
			s_typed = (uint8_t)d;               /* a second digit may follow: 10 to 24 */
			s_typed_at = gAppsUptimeMs;
		} else
			go_to((unsigned)d);                 /* 0 is ALL CHANNELS */
	} else if (k == KEY_ACT_MENU) {
		return pick();
	} else if (k == KEY_ACT_AB) {
		s_side ^= 1u;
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
	if (!s_z || !gAppsFlashOk) {
		if (full)
			message(s_z ? "NO FLASH" : "UPDATE THE SYSTEM", s_z ? "" : "ZONES NEED " ZONES_SYSTEM, s_z ? "" : "OR NEWER");
		s_clear = false;
		return APPS_STAY;
	}
	if (s_phase == P_READ) {
		read_live();
		if (s_slot >= SLOTS)
			ready();
		else if (full)
			message("READING CHANNELS", "", "");
		s_clear = s_phase == P_READ ? false : s_clear;
		return APPS_STAY;
	}
	if (s_state != T_OK) {
		if (full)
			message(s_state == T_BAD ? "ZONE TABLE IS BAD" : "NO ZONES", s_state == T_BAD ? "WRITE IT AGAIN FROM" : "WRITE ZONES FROM",
			        "CODEPLUG STUDIO");
		s_clear = s_changed = false;
		return APPS_STAY;
	}
	if (s_typed && gAppsUptimeMs - s_typed_at > 1500u) {   /* a lone 1 or 2 is zone 1 or 2 */
		go_to(s_typed);
		s_typed = 0;
		s_changed = true;
	}
	if (full || s_changed) {
		draw(full);
		s_clear = s_changed = false;
	}
	return APPS_STAY;
}

USER_APP("ZONES", enter, key, tick, leave,
	"UP/DN   MOVE\n0-9     GO TO ZONE\nA/B     WHICH SIDE\nMENU    USE THE ZONE\nEXIT    LEAVE");
