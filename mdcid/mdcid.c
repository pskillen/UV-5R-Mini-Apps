// MDC ID: shows the MDC1200 number a radio sends with PTT. Known from the RT-880 and UV-K5 firmwares. Receive only.
#include "app/userapp.h"
#include "radio/fskrx.h"

// MDC1200 is 1200 bit/s, each bit sent as the change from the one before. The end of its sync word 07 09 2A 44 6F as it is
// sent is 8DBF 6658; the BK4819's modem looks for its first half or all of it. 14 bytes follow: 16 x 7 interleaved, 7 of data and 7 of checks.
#define KEEP 5

static struct { uint16_t id; uint8_t op, arg, n; uint32_t at; } s_list[KEEP];
static uint32_t s_total, s_syncs;
static uint16_t s_w0;
static bool     s_wait, s_redraw;
static uint32_t s_next;

static uint16_t crc(const uint8_t *p, int n)               // CCITT, low bit first
{
	uint16_t c = 0;

	while (n--) {
		c ^= *p++;
		for (int i = 0; i < 8; i++)
			c = (uint16_t)(c >> 1 ^ (c & 1 ? 0x8408 : 0));
	}
	return (uint16_t)~c;
}

// raw: the 7 words after the sync word; how: bit 0 the bytes of a word swapped, bit 1 the bits of a byte, bit 2 all inverted
static bool decode(const uint16_t *raw, int how, uint8_t out[7])
{
	static uint8_t bits[112];
	uint8_t sent = 1;                                      // the last bit of the sync word

	for (int i = 0; i < 112; i++) {
		uint16_t w = raw[i / 16];
		int at = i % 16;
		if (how & 1)
			at ^= 8;
		if (how & 2)
			at ^= 7;
		sent ^= (uint8_t)((w >> (15 - at) & 1) ^ (how >> 2 & 1));
		bits[i] = sent;
	}
	memset(out, 0, 7);
	for (int i = 0; i < 56; i++)
		out[i / 8] |= (uint8_t)(bits[i % 7 * 16 + i / 7] << (i % 8));
	return crc(out, 4) == (out[4] | out[5] << 8) && (out[0] | out[1] | out[2] | out[3]);
}

static void got(const uint8_t *d)
{
	uint16_t id = (uint16_t)(d[2] << 8 | d[3]);

	s_total++;
	if (s_list[0].n && s_list[0].id == id && s_list[0].op == d[0] && s_list[0].arg == d[1]) {
		s_list[0].n += s_list[0].n < 255;
	} else {
		for (int i = KEEP - 1; i > 0; i--)
			s_list[i] = s_list[i - 1];
		s_list[0].id = id;
		s_list[0].op = d[0];
		s_list[0].arg = d[1];
		s_list[0].n = 1;
	}
	s_list[0].at = gAppsUptimeMs;
	s_redraw = true;
	RADIO_Beep(1200, 40);
}

static void enter(void)
{
	APP_HoldSaves(true);
	APP_OwnSide();
	FSKRX_Start(0);
	FSKRX_SetSync(0x8DBF, 0x6658);
	s_syncs = FSKRX_Stat()->syncs;
	s_redraw = true;
}

static void leave(void)
{
	FSKRX_SetSync(0, 0);
	FSKRX_Stop();
	APP_HoldSaves(false);
	RADIO_Apply();
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_HASH) {
		memset(s_list, 0, sizeof s_list);
		s_redraw = true;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		APP_Step(k == KEY_ACT_UP ? 1 : -1);
		s_redraw = true;
	}
	return APPS_STAY;
}

static const char *what(uint8_t op, uint8_t arg)
{
	return op == 0x01 ? arg & 0x80 ? "PTT" : "PTT END" : op == 0x00 ? "EMERGENCY" : op == 0x35 ? "CALL" : op == 0x63 ? "CHECK" :
	       op == 0x22 ? "STATUS?" : op == 0x46 ? "STATUS" : 0;
}
static char *hex(char *o, unsigned v, int n)
{
	while (n--) {
		unsigned d = v >> 4 * n & 15u;
		*o++ = (char)(d < 10 ? '0' + d : 'A' + d - 10);
	}
	*o = 0;
	return o;
}

static AppsResult_t tick(bool full)
{
	const uint8_t *f;
	const FskRxStat_t *st = FSKRX_Stat();
	char b[32], *o;
	uint16_t before = st->words;

	(void)FSKRX_Poll(&f);
	if (st->syncs != s_syncs) {
		s_syncs = st->syncs;
		s_w0 = before;
		s_wait = true;
		s_redraw = true;
	}
	// words come four at a time, so eight are there once the seven are
	if (s_wait && (uint16_t)(st->words - s_w0) >= 8u) {
		uint16_t raw[FSKRX_RAW];
		uint8_t d[7];
		unsigned n = FSKRX_Raw(raw), back = (uint16_t)(st->words - s_w0);
		s_wait = false;
		if (back <= n)
			for (int how = 0; how < 16; how++)            // the sync word's second half may still be there
				if (decode(raw + n - back + how / 8, how & 7, d)) {
					got(d);
					break;
				}
	}
	if (full)
		Clear("MDC ID", "");
	if (full || s_redraw || gAppsUptimeMs >= s_next) {
		s_redraw = false;
		s_next = gAppsUptimeMs + 1000;
		APPS_FormatMhz(b, APP_Vfo()->freq);
		UI_TitleRight(b, COLOR_INFO);
		if (s_list[0].n) {
			hex(b, s_list[0].id, 4);
			PrintBig(18, b, COLOR_RX);
		} else
			UI_PrintString("----", 4, 18, COLOR_FAINT, COLOR_BG, 2);
		for (int i = 0; i < KEEP; i++) {
			b[0] = 0;
			if (s_list[i].n) {
				const char *t = what(s_list[i].op, s_list[i].arg);
				o = hex(b, s_list[i].id, 4);
				o = Put(o, " ");
				if (t)
					o = Put(o, t);
				else
					o = hex(hex(o, s_list[i].op, 2), s_list[i].arg, 2);
				if (s_list[i].n > 1)
					o = PutInt(Put(o, " X"), s_list[i].n);
				Put(PutInt(Put(o, " "), (int)((gAppsUptimeMs - s_list[i].at) / 60000u)), "M");
			}
			Print(2 + i, b, i ? COLOR_DIM : COLOR_TEXT);
		}
		o = PutInt(Put(b, "HEARD "), (int)st->syncs);
		PutInt(Put(o, "  GOOD "), (int)s_total);
		Print(8, b, COLOR_DIM);
		Print(9, "UP/DN TUNE  # CLEAR", COLOR_DIM);
	}
	return APPS_STAY;
}

USER_APP("MDC ID", enter, key, tick, leave, "SHOWS MDC1200 UNIT\nNUMBERS HEARD\nUP/DN  TUNE\n#  CLEAR\nEXIT  LEAVE");
