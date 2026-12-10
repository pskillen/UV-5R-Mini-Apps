/* FLASHMAP: a read-only map of the UV-5R Mini's external SPI flash (2 MB).
 *
 * Copyright 2026 Armel F4HWN
 * Licensed under the Apache License, Version 2.0 (the "License"); you may not use this file except in compliance with
 * the License. You may obtain a copy of the License at http://www.apache.org/licenses/LICENSE-2.0
 *
 * Idea and layout after the UV-K1 flashmap app by Armel F4HWN, Apache 2.0. This is a new implementation for the
 * Open-UV5R-Mini UV-5R Mini app interface (app/userapp.h), not a translation of that source: the UV-K1 has another
 * flash chip, another storage API, multiboot and its own drawing calls. Here the only flash call is EXTFLASH_Read;
 * nothing is erased or programmed, so the radio's flash is left exactly as it was.
 *
 * The map (driver/extflash.h, store/zones.h, module/shelf.h):
 *   0x000000-0x00AFFF  channels, settings and the apps' own stores (the erase/write area)
 *   0x00B000-0x00BFFF  outside the fence: not written by the system
 *   0x00C000-0x00CFFF  the zone table (MMZ1, written by programming)
 *   0x00D000-0x0BFFFF  not mapped here; the calibration is in it, at 0xF000
 *   0x0C0000-0x0C7FFF  the power-on picture, 128x128 RGB565
 *   0x0C8000-0x0C8FFF  outside every area
 *   0x0C9000-0x0FFFFF  a system patch on its way
 *   0x100000-0x1FFFFF  the shelf: each app's ShelfHead_t in the first page of its sectors, its image after it
 *
 * Screen 1, the list: UP/DOWN pick a region (the shelf's apps are rows of their own, read from their heads). The
 * top of the screen shows the picked row's name, address range, size and how much of it reads 0xFF, counted a
 * sector per tick; the list below shows every region and app with its name and size. MENU opens the dump.
 *
 * Screen 2, the dump: the picked region, 10 lines of 4 bytes in hex or 14 characters of text, UP/DOWN a page, STAR
 * hex or text, 0-9 a tenth of the region, MENU or EXIT back to the list; EXIT on the list leaves the app.
 */
#include "app/userapp.h"
#include "driver/extflash.h"       /* EXTFLASH_Read: the only flash call the app makes */

#define FM_ZONES        8u
#define FM_APPS         64u             /* module/shelf.h SHELF_MAX */
#define FM_ROW_NONE     0xFFu

#define SHELF_BASE      0x100000u       /* EXTFLASH_APPS_LO */
#define SHELF_END       0x200000u       /* EXTFLASH_APPS_HI */
#define SHELF_SECTOR    0x1000u
#define SHELF_PAGE      256u
#define SHELF_FIRST     1u              /* sector 0 says the area is the shelf's */
#define SHELF_LAST      255u
#define SHELF_MAGIC     0x31504158u     /* "XAP1" */
#define SHELF_NAME_MAX  12u             /* a head's name is 12 characters and a zero */

#define SCAN_CHUNK      4096u           /* bytes counted per tick */
#define SCAN_PIECE      256u

#define LIST_TOP        45u
#define LIST_STEP       9u
#define LIST_ROWS       9u

#define DUMP_TOP        22u
#define DUMP_STEP       9u
#define DUMP_LINES      10u
#define DUMP_HEX_BYTES  4u
#define DUMP_TEXT_BYTES 14u

/* module/shelf.h ShelfHead_t, as it is in the flash (44 bytes) */
typedef struct {
	uint32_t magic, size, crc;          /* of the image */
	uint8_t  id, flags, sectors, zero;
	uint16_t ver, layout, api_major, api_count;
	char     name[16];
	uint32_t check;
} FmHead_t;

_Static_assert(sizeof(FmHead_t) == 44u, "ShelfHead_t changed");
_Static_assert(offsetof(FmHead_t, name) == 24u, "ShelfHead_t changed");
_Static_assert(offsetof(FmHead_t, check) == 40u, "ShelfHead_t changed");
_Static_assert(SHELF_BASE + SHELF_LAST * SHELF_SECTOR + SHELF_SECTOR <= SHELF_END, "the shelf does not fit");

typedef struct {
	uint32_t    lo, hi;
	const char *name;
} FmZone_t;

static const FmZone_t s_zone[FM_ZONES] = {
	{ 0x000000u, 0x00AFFFu, "STORE"   },   /* channels, settings, the apps' own stores */
	{ 0x00B000u, 0x00BFFFu, "SPARE"   },
	{ 0x00C000u, 0x00CFFFu, "ZONES"   },   /* the zone table */
	{ 0x00D000u, 0x0BFFFFu, "OTHER"   },   /* includes the calibration at 0xF000 */
	{ 0x0C0000u, 0x0C7FFFu, "PICTURE" },   /* the power-on picture */
	{ 0x0C8000u, 0x0C8FFFu, "SPARE"   },
	{ 0x0C9000u, 0x0FFFFFu, "STAGE"   },   /* a system patch on its way */
	{ 0x100000u, 0x1FFFFFu, "APPS"    },   /* the shelf */
};

static uint8_t  s_app_sector[FM_APPS];    /* each shelf app's first sector, and how many it has */
static uint8_t  s_app_sectors[FM_APPS];
static uint8_t  s_apps;
static uint8_t  s_sel, s_top;             /* the picked row, the first one shown */
static bool     s_full, s_line;           /* what the next tick draws */

static uint8_t  s_scan_row;               /* the row the count is of, FM_ROW_NONE: none */
static uint32_t s_scan_lo, s_scan_len, s_scan_at, s_scan_blank;
static bool     s_scan_done;

static bool     s_dump;
static uint8_t  s_dump_sel;
static uint32_t s_dump_lo, s_dump_hi, s_dump_at;
static bool     s_dump_text;

/* ---------------------------------------------------------------- text */

static uint8_t tlen(const char *t)
{
	uint8_t n = 0u;

	while (t[n])
		n++;
	return n;
}

static char hexd(uint8_t v)
{
	if (v < 10u)
		return (char)('0' + (int)v);
	return (char)('A' + (int)v - 10);
}

static char *put_hex(char *o, uint32_t v, uint8_t digits)
{
	for (int8_t i = (int8_t)(digits - 1u); i >= 0; i--)
		*o++ = hexd((uint8_t)(v >> (4 * i)) & 0x0Fu);
	*o = 0;
	return o;
}

/* "44.0K", "1.0M", "512B" */
static char *put_size(char *o, uint32_t bytes)
{
	if (bytes >= 1024u * 1024u) {
		const uint32_t m10 = (bytes * 10u + 1024u * 1024u / 2u) / (1024u * 1024u);
		o = PutInt(o, (int)(m10 / 10u));
		*o++ = '.';
		*o++ = (char)('0' + (m10 % 10u));
		*o++ = 'M';
	} else if (bytes >= 1024u) {
		const uint32_t k10 = (bytes * 10u + 512u) / 1024u;
		o = PutInt(o, (int)(k10 / 10u));
		*o++ = '.';
		*o++ = (char)('0' + (k10 % 10u));
		*o++ = 'K';
	} else {
		o = PutInt(o, (int)bytes);
		*o++ = 'B';
	}
	*o = 0;
	return o;
}

static void text_at(const char *t, uint8_t x, uint8_t y, uint16_t fg, uint16_t bg)
{
	UI_PrintString(t, x, y, fg, bg, 1);
}

static void text_right(const char *t, uint8_t y, uint16_t fg, uint16_t bg)
{
	const uint8_t w = (uint8_t)(6u * tlen(t));

	if (w + 2u >= LCD_WIDTH)
		UI_PrintString(t, 0u, y, fg, bg, 1);
	else
		UI_PrintString(t, (uint8_t)(LCD_WIDTH - w - 2u), y, fg, bg, 1);
}

/* ---------------------------------------------------------------- the shelf */

static bool name_ok(const char *n)
{
	for (unsigned i = 0; i < SHELF_NAME_MAX; i++) {
		const uint8_t c = (uint8_t)n[i];
		if (!c)
			return i > 0u;
		if (c < 0x20u || c > 0x7Eu)
			return false;
	}
	return false;
}

static void app_head(uint8_t k, FmHead_t *h)
{
	EXTFLASH_Read(SHELF_BASE + (uint32_t)s_app_sector[k] * SHELF_SECTOR, (uint8_t *)h, sizeof *h);
}

/* the apps on the shelf, the way SHELF_Init walks it: a good head says how many sectors it takes */
static void shelf_scan(void)
{
	FmHead_t h;

	s_apps = 0u;
	for (uint32_t s = SHELF_FIRST; s <= SHELF_LAST && s_apps < FM_APPS; ) {
		EXTFLASH_Read(SHELF_BASE + s * SHELF_SECTOR, (uint8_t *)&h, sizeof h);
		if (h.magic == SHELF_MAGIC && h.sectors != 0u && h.zero == 0u &&
		    s + h.sectors <= SHELF_LAST + 1u && name_ok(h.name)) {
			s_app_sector[s_apps] = (uint8_t)s;
			s_app_sectors[s_apps] = h.sectors;
			s_apps++;
			s += h.sectors;
		} else {
			s++;
		}
	}
}

/* ---------------------------------------------------------------- the rows */

static void row_range(uint8_t r, uint32_t *lo, uint32_t *hi)
{
	if (r < FM_ZONES) {
		*lo = s_zone[r].lo;
		*hi = s_zone[r].hi;
	} else {
		const uint8_t k = (uint8_t)(r - FM_ZONES);
		*lo = SHELF_BASE + (uint32_t)s_app_sector[k] * SHELF_SECTOR;
		*hi = *lo + (uint32_t)s_app_sectors[k] * SHELF_SECTOR - 1u;
	}
}

static void row_name(uint8_t r, char *out)
{
	if (r < FM_ZONES) {
		const char *n = s_zone[r].name;
		uint8_t i = 0u;

		while (n[i] && i < SHELF_NAME_MAX) {
			out[i] = n[i];
			i++;
		}
		out[i] = 0;
	} else {
		FmHead_t h;
		uint8_t i = 0u;

		app_head((uint8_t)(r - FM_ZONES), &h);
		while (i < SHELF_NAME_MAX && h.name[i]) {
			out[i] = h.name[i];
			i++;
		}
		out[i] = 0;
	}
}

/* ---------------------------------------------------------------- counting 0xFF */

static void scan_start(uint8_t r)
{
	uint32_t hi;

	row_range(r, &s_scan_lo, &hi);
	s_scan_row = r;
	s_scan_len = hi - s_scan_lo + 1u;
	s_scan_at = 0u;
	s_scan_blank = 0u;
	s_scan_done = s_scan_len == 0u;
	s_line = true;
}

static void scan_step(void)
{
	static uint8_t buf[SCAN_PIECE];
	uint32_t n = s_scan_len - s_scan_at;

	if (n > SCAN_CHUNK)
		n = SCAN_CHUNK;
	for (uint32_t off = 0u; off < n; ) {
		uint32_t piece = n - off;

		if (piece > SCAN_PIECE)
			piece = SCAN_PIECE;
		EXTFLASH_Read(s_scan_lo + s_scan_at + off, buf, piece);
		for (uint32_t i = 0u; i < piece; i++)
			s_scan_blank += buf[i] == 0xFFu;
		off += piece;
	}
	s_scan_at += n;
	if (s_scan_at >= s_scan_len)
		s_scan_done = true;
	s_line = true;
}

/* ---------------------------------------------------------------- the list */

static void draw_blank_line(void)
{
	char b[26], *o;

	ST7735S_FillRect(0, 33, LCD_WIDTH, 10, COLOR_BG);
	o = Put(b, "BLANK ");
	o = put_size(o, s_scan_blank);
	if (!s_scan_done) {
		const uint32_t pct = s_scan_len ? s_scan_at * 100u / s_scan_len : 100u;

		o = Put(o, " SCAN ");
		o = PutInt(o, (int)pct);
		Put(o, "%");
	} else {
		o = Put(o, " OF ");
		put_size(o, s_scan_len);
	}
	text_at(b, 3, 33, s_scan_done ? COLOR_TEXT : COLOR_WARN, COLOR_BG);
}

static void draw_list(void)
{
	char b[26], name[13], *o;
	uint32_t lo, hi;
	const uint8_t rows = (uint8_t)(FM_ZONES + s_apps);
	const uint8_t shown = rows < LIST_ROWS ? rows : LIST_ROWS;
	const uint8_t zone = s_sel < FM_ZONES ? s_sel : (uint8_t)(FM_ZONES - 1u);

	o = PutInt(b, zone + 1u);
	o = Put(o, "/");
	PutInt(o, FM_ZONES);
	Clear("FLASH MAP", b);

	row_name(s_sel, name);
	row_range(s_sel, &lo, &hi);
	text_at(name, 3, 13, COLOR_ACCENT, COLOR_BG);
	put_size(b, hi - lo + 1u);
	text_right(b, 13, COLOR_DIM, COLOR_BG);
	o = put_hex(b, lo, 6);
	*o++ = '-';
	put_hex(o, hi, 6);
	text_at(b, 3, 23, COLOR_TEXT, COLOR_BG);
	draw_blank_line();
	ST7735S_FillRect(0, 43, LCD_WIDTH, 1, COLOR_FAINT);

	for (uint8_t i = 0u; i < shown; i++) {
		const uint8_t r = (uint8_t)(s_top + i);
		const uint8_t y = (uint8_t)(LIST_TOP + i * LIST_STEP);
		const bool app = r >= FM_ZONES;
		const uint8_t x = app ? 10u : 3u;

		row_name(r, name);
		row_range(r, &lo, &hi);
		put_size(b, hi - lo + 1u);
		if (r == s_sel) {
			ST7735S_FillRect(0, (uint8_t)(y - 1u), LCD_WIDTH, 9, COLOR_ACCENT);
			text_at(name, x, y, COLOR_BG, COLOR_ACCENT);
			text_right(b, y, COLOR_BG, COLOR_ACCENT);
		} else {
			if (app)
				ST7735S_FillRect(4, y, 2, 8, COLOR_FAINT);
			text_at(name, x, y, app ? COLOR_DIM : COLOR_TEXT, COLOR_BG);
			text_right(b, y, COLOR_DIM, COLOR_BG);
		}
	}
}

/* ---------------------------------------------------------------- the dump */

static uint32_t dump_page(void)
{
	return DUMP_LINES * (s_dump_text ? DUMP_TEXT_BYTES : DUMP_HEX_BYTES);
}

static void dump_seek(uint32_t offset)
{
	const uint32_t page = dump_page();
	const uint32_t len = s_dump_hi - s_dump_lo + 1u;
	const uint32_t last = len > page ? len - page : 0u;

	offset = offset / page * page;
	if (offset > last)
		offset = last;
	s_dump_at = s_dump_lo + offset;
}

static void dump_step(int8_t direction)
{
	const int32_t offset = (int32_t)(s_dump_at - s_dump_lo) +
	                       (int32_t)direction * (int32_t)dump_page();

	dump_seek(offset < 0 ? 0u : (uint32_t)offset);
	s_full = true;
}

/* keys 0..9: the start, then a tenth of the region each */
static void dump_tenths(uint8_t tenths)
{
	const uint32_t len = s_dump_hi - s_dump_lo + 1u;

	dump_seek(len / 10u * tenths);
	s_full = true;
}

static void draw_dump(void)
{
	char b[56], name[13], *o;
	static uint8_t data[DUMP_TEXT_BYTES];
	const uint8_t per = s_dump_text ? DUMP_TEXT_BYTES : DUMP_HEX_BYTES;

	Clear("FLASH MAP", s_dump_text ? "TEXT" : "HEX");
	row_name(s_dump_sel, name);
	text_at(name, 3, 13, COLOR_ACCENT, COLOR_BG);
	put_hex(b, s_dump_at, 6);
	text_right(b, 13, COLOR_TEXT, COLOR_BG);

	for (uint8_t line = 0u; line < DUMP_LINES; line++) {
		const uint32_t at = s_dump_at + (uint32_t)line * per;
		uint8_t n;

		if (at > s_dump_hi)
			break;
		n = (uint8_t)(s_dump_hi - at + 1u);
		if (n > per)
			n = per;
		EXTFLASH_Read(at, data, n);
		o = put_hex(b, at, 6);
		*o++ = ' ';
		for (uint8_t i = 0u; i < n; i++) {
			if (s_dump_text) {
				const uint8_t c = data[i];
				*o++ = (c >= 0x20u && c <= 0x7Eu) ? (char)c : '.';
			} else {
				*o++ = hexd((uint8_t)(data[i] >> 4));
				*o++ = hexd((uint8_t)(data[i] & 0x0Fu));
				*o++ = ' ';
			}
		}
		if (!s_dump_text && n)
			o--;                    /* the last line's trailing space */
		*o = 0;
		text_at(b, 1, (uint8_t)(DUMP_TOP + line * DUMP_STEP), COLOR_TEXT, COLOR_BG);
	}
	text_at("UP/DN PAGE  *HEX  0-9", 1, 117, COLOR_DIM, COLOR_BG);
}

/* ---------------------------------------------------------------- the app */

static void select_row(uint8_t r)
{
	const uint8_t rows = (uint8_t)(FM_ZONES + s_apps);

	if (!rows)
		return;
	if (r >= rows)
		r = (uint8_t)(rows - 1u);
	s_sel = r;
	if (s_sel < s_top)
		s_top = s_sel;
	if (s_sel >= s_top + LIST_ROWS)
		s_top = (uint8_t)(s_sel - LIST_ROWS + 1u);
	scan_start(s_sel);
	s_full = true;
}

static void open_dump(void)
{
	s_dump_sel = s_sel;
	row_range(s_sel, &s_dump_lo, &s_dump_hi);
	s_dump_text = false;
	s_dump = true;
	dump_seek(0u);
	s_full = true;
}

static void enter(void)
{
	shelf_scan();
	s_sel = 0u;
	s_top = 0u;
	s_dump = false;
	s_dump_text = false;
	s_scan_row = FM_ROW_NONE;
	s_full = true;
	s_line = false;
	scan_start(0u);
}

static void leave(void) { }

static AppsResult_t key(KEY_Code_t k)
{
	const int digit = KEY_Digit(k);

	if (s_dump) {
		if (k == KEY_ACT_EXIT || k == KEY_ACT_MENU) {
			s_dump = false;
			select_row(s_dump_sel);       /* the list, on the row the dump was of */
		} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			dump_step(k == KEY_ACT_UP ? -1 : 1);
		else if (k == KEY_STAR) {
			const uint32_t offset = s_dump_at - s_dump_lo;

			s_dump_text = !s_dump_text;
			dump_seek(offset);
			s_full = true;
		} else if (digit >= 0)
			dump_tenths((uint8_t)digit);
		return APPS_STAY;
	}

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_UP) {
		if (s_sel)
			select_row((uint8_t)(s_sel - 1u));
	} else if (k == KEY_ACT_DOWN) {
		if (s_sel + 1u < FM_ZONES + s_apps)
			select_row((uint8_t)(s_sel + 1u));
	} else if (k == KEY_ACT_MENU)
		open_dump();
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full)
		s_full = true;
	if (!s_dump && !s_scan_done && s_scan_row == s_sel)
		scan_step();
	if (s_full) {
		s_full = false;
		s_line = false;
		if (s_dump)
			draw_dump();
		else
			draw_list();
	} else if (s_line && !s_dump) {
		s_line = false;
		draw_blank_line();
	}
	return APPS_STAY;
}

USER_APP("FLASHMAP", enter, key, tick, leave,
         "UP/DN   PICK A ZONE\nMENU    DUMP IT\nUP/DN   PAGE THE DUMP\n*       HEX OR TEXT\n0-9     TENTHS OF IT\nEXIT    BACK, LEAVE");
