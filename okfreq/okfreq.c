/* Open-UV5R-Mini: OK FREQS, Czech frequencies in groups: calling and simplex, the OK0 repeaters, the shared and
 * PMR446 channels, and air and weather to listen to. MENU on a frequency tunes the VFO of the selected side to
 * it: a repeater with its shift and its CTCSS tone on transmit, the rest simplex with no tone.
 *
 * A simplex frequency leaves the app for the main screen (APPS_TUNE). APPS_TUNE clears the shift, so a repeater is set
 * on gVfo here (APP_TuneFreq for VFO mode, then the shift and the tone, as NEAR RPTRS does) and the app closes with
 * APPS_EXIT, which goes back to the menu it was opened from.
 *
 * Tuning changes nothing about where transmitting is allowed: the radio's TX limits still apply, and each group's note
 * says who may transmit there. Data: see DATA.md beside this file.
 *
 * While a group is open, the selected side is on the selected row (apply): it is heard, and PTT transmits there
 * without leaving the app, a repeater with its shift and tone. Leaving puts the side back as it was.
 *
 * MENU on a row asks: 1 into the lowest empty memory (SYS_FEATURE_MEMORY), the app stays open; 2 the VFO, as before.
 *
 * Keys: UP / DOWN choose, MENU opens a group or asks, two digits go to that row of a group, PTT transmits on the
 * row, EXIT back. */
#include "app/userapp.h"
#include "app/keys.h"
#include "radio/radio.h"
#include "ui/screen_main.h"
#include "ui/screen_menu.h"

#define APP_VERSION "1.7"
#define APP_AUTHOR  "@michalsiman"
#define APP_SYSTEM  "1.0.23"
#define APP_WARN    "Tuning does not make transmitting legal. Amateur bands need a licence."

enum { F_NARROW = 1, F_RX = 2, F_1W = 4, F_5W = 8, F_TSQL = 16 };
/* narrow FM; listen only; the most a shared channel allows; the repeater sends the tone too, so it is the receive
 * tone as well */

typedef struct {
	uint32_t f;                             /* receive, 10 Hz */
	int16_t  off;                           /* transmit - receive, kHz; 0 simplex */
	uint16_t tone;                          /* CTCSS on transmit, 0.1 Hz; 0 none */
	uint8_t  fl;
	char     name[20];                      /* the row: 19 characters fit beside the corner */
} Ent_t;

/* Sources and dates: DATA.md. */
static const Ent_t CALL[] = {
	{ 14550000u, 0, 0, 0, "2M VOLACI S20" },
	{ 14552500u, 0, 0, 0, "2M SIMPLEX 145.525" },
	{ 14555000u, 0, 0, 0, "2M SIMPLEX 145.550" },
	{ 14557500u, 0, 0, 0, "2M SIMPLEX 145.575" },
	{ 14480000u, 0, 0, 0, "APRS 144.800" },
	{ 14580000u, 0, 0, F_RX, "ISS HLAS" },
	{ 14582500u, 0, 0, 0, "ISS APRS" },
	{ 43350000u, 0, 0, 0, "70CM VOLACI U280" },
	{ 43340000u, 0, 0, 0, "70CM SIMPL. 433.400" },
	{ 43342500u, 0, 0, 0, "70CM SIMPL. 433.425" },
	{ 43345000u, 0, 0, 0, "70CM SIMPL. 433.450" },
	{ 43347500u, 0, 0, 0, "70CM SIMPL. 433.475" },
	{ 43352500u, 0, 0, 0, "70CM SIMPL. 433.525" },
	{ 43355000u, 0, 0, 0, "70CM SIMPL. 433.550" },
	{ 43357500u, 0, 0, 0, "70CM SIMPL. 433.575" },
	{ 43780000u, 0, 0, F_RX, "ISS REPEATER DOLU" },
};

static const Ent_t RPT2[] = {
	{ 14566250u, -600, 1035, 0, "OK0AA MESNICE" },
	{ 14576250u, -600, 885, 0, "OK0AC DRAHLIN" },
	{ 14576250u, -600, 1365, 0, "OK0ACC OBECNICE" },
	{ 14560000u, -600, 0, 0, "OK0AD OSTRAVA-PORUB" },
	{ 14561250u, -600, 770, F_TSQL, "OK0AE KRKAVEC" },   /* 77.0 RX and TX: the author, 2026-12-21 */
	{ 14573750u, -600, 0, 0, "OK0AH UHERSKY BROD" },
	{ 14572500u, -600, 0, 0, "OK0B JABLONEC N.N." },
	{ 14570000u, -600, 1365, 0, "OK0C CERNA HORA" },
	{ 14565000u, -600, 885, 0, "OK0D LYSA HORA" },
	{ 14558750u, -600, 0, 0, "OK0DHD BLANSKO" },
	{ 14565000u, -600, 1000, 0, "OK0E KLINOVEC" },
	{ 14557500u, -600, 0, 0, "OK0EB KLET" },
	{ 14577500u, -600, 1365, 0, "OK0F SUCHY VRCH" },
	{ 14567500u, -600, 885, 0, "OK0H DEVIN" },
	{ 14578750u, -600, 0, 0, "OK0I TEPLICE" },
	{ 14575000u, -600, 885, 0, "OK0K KLADNO" },
	{ 14573750u, -600, 0, 0, "OK0L KLATOVY" },
	{ 14560000u, -600, 885, 0, "OK0N PRAHA-ZIZKOV" },
	{ 14560000u, -600, 1365, 0, "OK0O OLOMOUC" },
	{ 14563750u, -600, 1365, 0, "OK0OZL ZLIN" },
	{ 14571250u, -600, 885, 0, "OK0PI PISEK-JARNIK" },
	{ 14578750u, -600, 1188, 0, "OK0S PARDUBICE" },
	{ 14578750u, -600, 885, 0, "OK0T TEPLICE-DOUBRA" },
	{ 14561250u, -600, 719, 0, "OK0YSF KOTVRDOVICE" },
};

static const Ent_t RPT70[] = {
	{ 43892500u, -7600, 885, 0, "OK0BAB BRNO-LESNA" },
	{ 43875000u, -7600, 885, 0, "OK0BAD PISEK-BRDY" },
	{ 43885000u, -7600, 885, 0, "OK0BAF SVRATOUCH" },
	{ 43860000u, -7600, 0, 0, "OK0BAF SVRATOUCH 2" },
	{ 43930000u, -7600, 885, 0, "OK0BAP LITOMYSL" },
	{ 43912500u, -7600, 885, 0, "OK0BBF SUCHY VRCH" },
	{ 43907500u, -7600, 0, 0, "OK0BBK KOZAKOV" },
	{ 43870000u, -7600, 1365, 0, "OK0BC LYSA HORA KRK" },
	{ 43890000u, -7600, 0, 0, "OK0BCA LISCI HORA" },
	{ 43877500u, -7600, 825, 0, "OK0BCN NACHOD" },
	{ 43865000u, -7600, 825, 0, "OK0BD OSTRAVA" },
	{ 43942500u, -7600, 825, 0, "OK0BDL LYSA HORA" },
	{ 43865000u, -7600, 885, 0, "OK0BE KLINOVEC" },
	{ 43921250u, -7600, 885, 0, "OK0BEA KLASTEREC N." },
	{ 43927500u, -7600, 885, 0, "OK0BEZ ZATEC" },
	{ 43927500u, -7600, 885, 0, "OK0BF HOLY KOPEC" },
	{ 43885000u, -7600, 885, 0, "OK0BG C.BUDEJOVICE" },
	{ 43900000u, -7600, 885, 0, "OK0BH DEVIN" },
	{ 43922500u, -7600, 885, 0, "OK0BHJ KARASIN" },
	{ 43925000u, -7600, 885, 0, "OK0BHS TRAVICNA" },
	{ 43942500u, -7600, 885, 0, "OK0BKA KNEZEVES" },
	{ 43932500u, -7600, 885, 0, "OK0BKO BLANSKO" },
	{ 43862500u, -7600, 885, 0, "OK0BNH CERNOLICE" },
	{ 43877500u, -7600, 885, 0, "OK0BNJ KOZLOV" },
	{ 43867500u, -7600, 885, 0, "OK0BPL PLZEN-RADYNE" },
	{ 43872500u, -7600, 770, 0, "OK0BR PRAHA-BRDY" },
	{ 43937500u, -7600, 1035, 0, "OK0BRN BRNO-KOHOUTO" },
	{ 43875000u, -7600, 1188, 0, "OK0BS PARDUBICE" },
	{ 43915000u, -7600, 885, 0, "OK0BZ ZNOJMO" },
	{ 43940000u, -7600, 797, 0, "OK0BZR VYSOKE U ZDA" },
	{ 43830000u, -7600, 885, 0, "OK0DAS SNEZKA" },
	{ 43863750u, -7600, 0, 0, "OK0DIT DEVET KRIZU" },
	{ 43837500u, -7600, 770, 0, "OK0DNS JESTEDKA" },
	{ 43948750u, -7600, 885, 0, "OK0DOV OSTRAVA-PORU" },
	{ 43895000u, -7600, 797, 0, "OK0N PRAHA-ZIZKOV" },
	{ 43955000u, -7600, 885, 0, "OK0NCC CUKRAK" },
	{ 43880000u, -7600, 885, 0, "OK0T TEPLICE" },
	{ 43935000u, -7600, 885, 0, "OK0X PRADED" },
};

static const Ent_t SHARED[] = {
	{ 17265000u, 0, 0, F_NARROW | F_5W, "VHF1 172.650  5 W" },
	{ 17272500u, 0, 0, F_NARROW | F_1W, "VHF2 172.725  1 W" },
	{ 17295000u, 0, 0, F_NARROW | F_5W, "VHF3 172.950  5 W" },
	{ 17297500u, 0, 0, F_NARROW | F_5W, "VHF4 172.975  5 W" },
	{ 17305000u, 0, 0, F_NARROW | F_1W, "VHF5 173.050  1 W" },
	{ 44220000u, 0, 0, F_NARROW | F_5W, "UHF1 442.200  5 W" },
	{ 44222500u, 0, 0, F_NARROW | F_5W, "UHF2 442.225  5 W" },
	{ 44225000u, 0, 0, F_NARROW | F_5W, "UHF3 442.250  5 W" },
	{ 44227500u, 0, 0, F_NARROW | F_5W, "UHF4 442.275  5 W" },
	{ 44849000u, 0, 0, F_NARROW | F_5W, "UHF5 448.490  5 W" },
	{ 44857000u, 0, 0, F_NARROW | F_5W, "UHF6 448.570  5 W" },
	{ 44861000u, 0, 0, F_NARROW | F_5W, "UHF7 448.610  5 W" },
	{ 44977000u, 0, 0, F_NARROW | F_1W, "UHF8 449.770  1 W" },
	{ 44981000u, 0, 0, F_NARROW | F_1W, "UHF9 449.810  1 W" },
};

static const Ent_t AIR[] = {
	{ 12150000u, 0, 0, F_RX, "NOUZOVA 121.500" },
	{ 12610000u, 0, 0, F_RX, "INFO ZAPAD 126.100" },
	{ 13617500u, 0, 0, F_RX, "INFO VYCHOD 136.175" },
	{ 13627500u, 0, 0, F_RX, "INFO MORAVA 136.275" },
	{ 12552500u, 0, 0, F_RX, "VOLMET 125.525" },
	{ 12215833u, 0, 0, F_RX, "PRG ATIS 122.160" },
	{ 12005833u, 0, 0, F_RX, "PRG DEL 120.060" },
	{ 12190833u, 0, 0, F_RX, "PRG GND 121.910" },
	{ 13455833u, 0, 0, F_RX, "PRG TWR 134.560" },
	{ 11810833u, 0, 0, F_RX, "PRG TWR2 118.110" },
	{ 12052500u, 0, 0, F_RX, "PRAHA APP 120.530" },
	{ 12757500u, 0, 0, F_RX, "PRAHA APP2 127.580" },
	{ 13110000u, 0, 0, F_RX, "BRQ ATIS 131.105" },
	{ 11960000u, 0, 0, F_RX, "BRQ TWR 119.605" },
	{ 12542500u, 0, 0, F_RX, "BRQ GND 125.430" },
	{ 12735000u, 0, 0, F_RX, "BRQ APP 127.350" },
	{ 11805000u, 0, 0, F_RX, "OSR ATIS 118.055" },
	{ 12852500u, 0, 0, F_RX, "OSR DEL 128.525" },
	{ 12080000u, 0, 0, F_RX, "OSR TWR 120.805" },
	{ 11870000u, 0, 0, F_RX, "OSR TWR2 118.700" },
	{ 11937500u, 0, 0, F_RX, "OSR APP 119.375" },
	{ 12764167u, 0, 0, F_RX, "KLV ATIS 127.640" },
	{ 12122500u, 0, 0, F_RX, "KLV TWR 121.230" },
	{ 11865000u, 0, 0, F_RX, "KLV APP 118.650" },
	{ 12015000u, 0, 0, F_RX, "PED TWR 120.155" },
	{ 12020000u, 0, 0, F_RX, "PED TWR2 120.205" },
	{ 12836667u, 0, 0, F_RX, "PED RADAR 128.365" },
	{ 12405000u, 0, 0, F_RX, "RADAR SEC 124.050" },
	{ 12712500u, 0, 0, F_RX, "ACC SL 127.125" },
	{ 12782500u, 0, 0, F_RX, "ACC NL 127.825" },
};

typedef struct {
	const char  *name;
	const char  *title;                     /* the group's own screen: short, the corner beside it */
	const Ent_t *list;                      /* 0: made by gen() */
	uint8_t      n;
	const char  *note;                      /* under a group's name in the group list */
} Group_t;

#define COUNT(a) ((uint8_t)(sizeof (a) / sizeof (a)[0]))

static const Group_t GROUPS[] = {
	{ "VOLACI A SIMPLEX", "VOLANI",   CALL,   COUNT(CALL),   "S LICENCI RADIOAMAT." },
	{ "PREVADECE 2M",     "PREV 2M",  RPT2,   COUNT(RPT2),   "S LICENCI, TON SAM" },
	{ "PREVADECE 70CM",   "PREV 70CM", RPT70,  COUNT(RPT70),  "S LICENCI, TON SAM" },
	{ "SDILENE KANALY",   "SDILENE",  SHARED, COUNT(SHARED), "VO-R/16, UZKE FM" },
	{ "PMR446",           "PMR446",   0,      16,            "S UV-5R JEN POSLECH" },
	{ "LETECTVI",         "LETECTVI", AIR,    COUNT(AIR),    "JEN POSLECH" },
	{ "O APLIKACI",       "INFO",     0,      0,             "HLASENI CHYB" },
};
#define NG ((int)COUNT(GROUPS))
#define G_PMR 4
#define G_INFO 6                            /* no rows: a text about the app */

static int8_t  s_g;                         /* the open group, -1 the group list */
static uint8_t s_sel, s_top, s_gsel, s_gtop;
static int8_t  s_typed;                     /* the first of two digits, or -1 */
static bool    s_full;                      /* the rows changed: draw them all */
static Ent_t   s_gen;                       /* PMR446 rows are made here */
static char    s_rows[UI_MENU_ROWS][20], s_value[16], s_note[22];
static Vfo_t   s_saved;                     /* the side as it was before the app tuned it */
static bool    s_own;                       /* the side is on the selected row: s_saved holds what goes back */
static bool    s_ask;                       /* MENU on a row: memory or VFO? */
static uint8_t s_ask_sel;                   /* 0 memory, 1 VFO */
static int16_t s_free;                      /* the first empty memory, 0-based, or -1 */
static char    s_msg[22];                   /* a line under the frequency for a moment, or "" */
static uint32_t s_msg_until;

static char *put(char *o, const char *s)
{
	while (*s)
		*o++ = *s++;
	*o = 0;
	return o;
}

/* "PMR 1" ... "PMR 16": 446.00625 MHz + 12.5 kHz a channel. The only group made here (G_PMR). */
static const Ent_t *gen(int g, int i)
{
	char *o;

	(void)g;
	s_gen.f = 44600625u + (uint32_t)i * 1250u;
	s_gen.fl = F_NARROW | F_RX;               /* PMR446: 0.5 W and a fixed antenna */
	o = put(s_gen.name, "PMR ");
	s_gen.off = 0;
	s_gen.tone = 0;
	PutInt(o, i + 1);
	return &s_gen;
}

static const Ent_t *ent(int g, int i)
{
	return GROUPS[g].list ? &GROUPS[g].list[i] : gen(g, i);
}

/* "-600K  T88.5", "-600K  T77.0 RX+TX", "-7.6M", "NFM MAX 5 W", "JEN POSLECH" */
static void note_of(char *b, const Ent_t *e)
{
	char *o = b;

	*o = 0;
	if (e->fl & F_RX) {
		put(o, "JEN POSLECH");
		return;
	}
	if (e->fl & (F_1W | F_5W)) {
		put(o, e->fl & F_1W ? "NFM MAX 1 W" : "NFM MAX 5 W");
		return;
	}
	if (e->off) {
		int k = e->off < 0 ? -e->off : e->off;
		*o++ = e->off < 0 ? '-' : '+';
		if (k % 1000) {
			if (k >= 1000) {
				o = PutInt(o, k / 1000);
				*o++ = '.';
				o = PutInt(o, k % 1000 / 100);
				*o++ = 'M';
			} else {
				o = PutInt(o, k);
				*o++ = 'K';
			}
		} else {
			o = PutInt(o, k / 1000);
			*o++ = 'M';
		}
		*o = 0;
	} else
		o = put(o, e->fl & F_NARROW ? "NFM" : "FM");
	if (e->tone) {
		o = put(o, "  T");
		o = PutInt(o, e->tone / 10);
		*o++ = '.';
		o = PutInt(o, e->tone % 10);
		*o = 0;
		if (e->fl & F_TSQL)
			put(o, " RX+TX");            /* "-600K  T77.0 RX+TX" */
	}
}

/* the memory's name, 12 characters at most: the row's text cut at a space ("OK0BAB", "VHF1 172.650", "PRG ATIS") */
static void name_of(char *b, const Ent_t *e)
{
	int n = 0, cut = 0;

	while (n < 12 && e->name[n]) {
		if (e->name[n] == ' ')
			cut = n;
		n++;
	}
	if (e->name[n] && e->name[n] != ' ' && cut)
		n = cut;
	memcpy(b, e->name, (size_t)n);
	b[n] = 0;
}

/* The lowest empty memory, 0-based, or -1. CHANNEL_Next reads one slot a step, so this reads the filled ones at the
 * start and one more. */
static int16_t free_slot(void)
{
	int n = -1, x;

	if (!gAppsFlashOk)
		return -1;
	for (;;) {
		x = CHANNEL_Next(n, +1);
		if (x < 0)
			return 0;
		if (x != n + 1)
			return n + 1 < (int)CHANNEL_COUNT ? (int16_t)(n + 1) : -1;
		n = x;
	}
}

static void say(const char *s)
{
	put(s_msg, s);
	s_msg_until = gAppsUptimeMs + 2000u;
}

/* the row into memory s_free: receive only for a listen-only row, low power on a 1 W channel, in the scan */
static void save_row(const Ent_t *e)
{
	const MemoryFeature_t *mem = (const MemoryFeature_t *)SYS_Feature(SYS_FEATURE_MEMORY, MEMORY_FEATURE_REV);
	Channel_t c;
	char *o;

	if (s_free < 0) {
		say(gAppsFlashOk ? "PAMET JE PLNA" : "PAMET NEJDE");
		return;
	}
	if (!mem || mem->size < offsetof(MemoryFeature_t, save) + sizeof mem->save) {
		say("SYSTEM NEUMI ULOZIT");
		return;
	}
	memset(&c, 0, sizeof c);
	c.rx = e->f;
	c.tx = e->fl & F_RX ? 0 : e->off ? (uint32_t)((int32_t)e->f + (int32_t)e->off * 100) : e->f;
	c.tx_tone = e->off ? e->tone : 0;
	c.rx_tone = e->fl & F_TSQL ? e->tone : 0;
	c.low_power = (e->fl & F_1W) != 0;
	c.narrow = (e->fl & F_NARROW) != 0;
	c.scan = true;
	name_of(c.name, e);
	if (!mem->save((uint16_t)s_free, &c)) {
		say("ULOZENI SELHALO");
		return;
	}
	o = put(s_msg, "ULOZENO DO ");
	*o++ = (char)('0' + (s_free + 1) / 100);
	*o++ = (char)('0' + (s_free + 1) / 10 % 10);
	*o++ = (char)('0' + (s_free + 1) % 10);
	*o = 0;
	s_msg_until = gAppsUptimeMs + 2000u;
}

static void corner(char *c, int sel, int n)
{
	char *p = c;

	if (s_typed >= 0) {
		p = PutInt(p, s_typed);
		put(p, "_");
		return;
	}
	p = PutInt(p, sel + 1);
	*p++ = '/';
	PutInt(p, n);
}

static void draw(bool full)
{
	UiMenu_t m;
	int n, sel, top;

	full = full || s_full;
	s_full = false;
	memset(&m, 0, sizeof m);
	m.cursor = -1;
	if (s_ask) {
		const Ent_t *e = ent(s_g, s_sel);
		char *o;
		m.title = "ULOZIT";
		if (s_free >= 0) {
			o = put(s_rows[0], "DO PAMETI ");
			*o++ = (char)('0' + (s_free + 1) / 100);
			*o++ = (char)('0' + (s_free + 1) / 10 % 10);
			*o++ = (char)('0' + (s_free + 1) % 10);
			*o = 0;
		} else
			put(s_rows[0], gAppsFlashOk ? "PAMET JE PLNA" : "PAMET NEJDE");
		m.name[0] = s_rows[0];
		m.name[1] = "NALADIT VFO";
		m.num[0] = 1;
		m.num[1] = 2;
		UI_FormatFreq(s_value, e->f);
		name_of(s_note, e);
		m.value = s_value;
		m.note = s_note;
		m.count = 2;
		m.sel = s_ask_sel;
		UI_MenuDraw(&m, full);
		return;
	}
	if (s_g == G_INFO) {
		if (!full)
			return;
		Clear("O APLIKACI", APP_VERSION);
		Print(0, "OK FREQS " APP_VERSION, COLOR_TEXT);
		Print(1, "CESKE KMITOCTY", COLOR_DIM);
		Print(3, "NASLI JSTE CHYBU NEBO", COLOR_TEXT);
		Print(4, "SPATNY UDAJ? NAHLASTE", COLOR_TEXT);
		Print(5, "TO JAKO ISSUE:", COLOR_TEXT);
		Print(6, "GITHUB.COM/", COLOR_ACCENT);
		Print(7, "MICHALSIMAN/", COLOR_ACCENT);
		Print(8, "UV-5R-MINI-APPS", COLOR_ACCENT);
		Print(9, "EXIT  ZPET", COLOR_DIM);
		return;
	}
	if (s_g < 0) {
		n = NG;
		sel = s_gsel;
		top = s_gtop;
		m.title = "OK FREQS";
		for (int r = 0; r < UI_MENU_ROWS && top + r < n; r++) {
			m.name[r] = GROUPS[top + r].name;
			m.num[r] = (uint8_t)(top + r + 1);   /* the digit that opens it */
		}
		if (sel == G_INFO)
			put(s_value, APP_VERSION);
		else
			PutInt(s_value, GROUPS[sel].n);
		m.value = s_value;
		m.note = GROUPS[sel].note;
	} else {
		const Ent_t *e;
		n = GROUPS[s_g].n;
		sel = s_sel;
		top = s_top;
		m.title = GROUPS[s_g].title;
		for (int r = 0; r < UI_MENU_ROWS && top + r < n; r++) {
			e = ent(s_g, top + r);
			memcpy(s_rows[r], e->name, sizeof s_rows[r]);
			m.name[r] = s_rows[r];
		}
		e = ent(s_g, sel);
		UI_FormatFreq(s_value, e->f);
		if (s_msg[0])
			put(s_note, s_msg);
		else
			note_of(s_note, e);
		m.value = s_value;
		m.note = s_note;
	}
	m.count = (uint8_t)n;
	m.sel = (uint8_t)sel;
	m.top = (uint8_t)top;
	m.corner_warn = s_typed >= 0;
	corner(m.corner, sel, n);
	UI_MenuDraw(&m, full);
}

/* the selection to row i of n, the top following it */
static void go(uint8_t *sel, uint8_t *top, int i)
{
	uint8_t t = *top;

	*sel = (uint8_t)i;
	if (i < t)
		t = (uint8_t)i;
	if (i >= t + UI_MENU_ROWS)
		t = (uint8_t)(i - UI_MENU_ROWS + 1);
	if (t != *top)
		s_full = true;
	*top = t;
}

/* The selected side on row e while the app is open, as NEAR RPTRS does it: heard at once, and PTT transmits there
 * (ptt_stays), a repeater with its shift and tone. Nothing is saved meanwhile (APP_HoldSaves); release() puts the
 * side back. A listen-only row is rx_only, so PTT is refused there. */
static void apply(const Ent_t *e)
{
	uint8_t vol = gVfo.volume;

	if (!s_own) {
		APP_OwnSide();                      /* off the other side, if dual watch was there */
		s_saved = gVfo;
		APP_HoldSaves(true);
		s_own = true;
	}
	gVfo = s_saved;
	gVfo.volume = vol;
	gVfo.freq = e->f;
	gVfo.tx_freq = e->off ? (uint32_t)((int32_t)e->f + (int32_t)e->off * 100) : 0;
	gVfo.rx_only = (e->fl & F_RX) != 0;
	gVfo.mod = MOD_AUTO;
	gVfo.narrow = (e->fl & F_NARROW) != 0;
	gVfo.rx_tone = e->fl & F_TSQL ? e->tone : 0;   /* else hear everything on the output */
	gVfo.tx_tone = e->off ? e->tone : 0;
	gVfo.wfm = false;
	gVfo.ptt_id = 0;
	RADIO_Apply();
}

static void release(void)
{
	uint8_t vol;

	if (!s_own)
		return;
	if (RADIO_State() == RADIO_TX)
		RADIO_EndTx();
	vol = gVfo.volume;
	gVfo = s_saved;
	gVfo.volume = vol;
	RADIO_Apply();
	APP_HoldSaves(false);
	s_own = false;
}

static bool busy(void) { return s_own; }    /* dual watch waits while the side is on a row */

static AppsResult_t tune(const Ent_t *e)
{
	if (!e->off) {
		gVfo.mod = MOD_AUTO;                /* AM in the air band, FM elsewhere */
		gVfo.narrow = (e->fl & F_NARROW) != 0;
		gVfo.rx_tone = gVfo.tx_tone = 0;
		gAppsTune = e->f;
		return APPS_TUNE;
	}
	if (!APP_TuneFreq(e->f))
		return APPS_STAY;
	gVfo.tx_freq = (uint32_t)((int32_t)e->f + (int32_t)e->off * 100);
	gVfo.rx_only = false;
	gVfo.mod = MOD_AUTO;
	gVfo.narrow = (e->fl & F_NARROW) != 0;
	gVfo.rx_tone = e->fl & F_TSQL ? e->tone : 0;   /* else hear everything on the output */
	gVfo.tx_tone = e->tone;
	RADIO_Apply();
	return APPS_EXIT;
}

static void enter(void)
{
	s_g = -1;
	s_typed = -1;
	s_own = false;
	s_ask = false;
	s_msg[0] = 0;
}

static void leave(void) { release(); }

static void open_group(int g)
{
	s_gsel = (uint8_t)g;
	s_g = (int8_t)g;
	s_sel = s_top = 0;
	s_full = true;
	if (g != G_INFO)
		apply(ent(g, 0));
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);
	int n = s_g < 0 ? NG : GROUPS[s_g].n;
	uint8_t *sel = s_g < 0 ? &s_gsel : &s_sel, *top = s_g < 0 ? &s_gtop : &s_top;
	uint8_t was = *sel;

	if (RADIO_State() == RADIO_TX)          /* the row stays where it transmits */
		return APPS_STAY;
	if (s_ask) {                            /* MENU on a row: 1 memory, 2 VFO */
		int d2 = KEY_Digit(k);
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			s_ask_sel ^= 1u;
		else if (k == KEY_ACT_EXIT)
			s_ask = false;
		else if (k == KEY_ACT_MENU || d2 == 1 || d2 == 2) {
			if (d2 > 0)
				s_ask_sel = (uint8_t)(d2 - 1);
			s_ask = false;
			if (s_ask_sel) {
				release();                  /* tune() starts from the side as it was */
				return tune(ent(s_g, s_sel));
			}
			save_row(ent(s_g, s_sel));
		} else
			return APPS_STAY;
		s_full = true;
		draw(false);
		return APPS_STAY;
	}
	s_msg[0] = 0;
	if (s_g == G_INFO) {                     /* the text: only EXIT */
		if (k != KEY_ACT_EXIT)
			return APPS_STAY;
		s_g = -1;
		s_full = true;
		draw(false);
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT) {
		if (s_typed >= 0)
			s_typed = -1;
		else if (s_g >= 0) {
			release();
			s_g = -1;
			s_full = true;
		} else
			return APPS_EXIT;
	} else if (d >= 0) {
		if (s_g < 0) {                      /* one digit opens a group */
			if (d >= 1 && d <= NG)
				open_group(d - 1);
		} else if (s_typed < 0 && n >= 10)
			s_typed = (int8_t)d;
		else {
			int i = (s_typed < 0 ? 0 : s_typed * 10) + d;
			s_typed = -1;
			if (i >= 1 && i <= n)
				go(sel, top, i - 1);
		}
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		s_typed = -1;
		go(sel, top, k == KEY_ACT_UP ? (*sel ? *sel - 1 : n - 1) : (*sel + 1 < n ? *sel + 1 : 0));
	} else if (k == KEY_ACT_MENU) {
		s_typed = -1;
		if (s_g >= 0) {                     /* ask: into a memory, or the VFO */
			s_ask = true;
			s_ask_sel = 0;
			s_free = free_slot();
			s_full = true;
			draw(false);
			return APPS_STAY;
		}
		open_group(s_gsel);
	} else
		return APPS_STAY;
	if (s_g >= 0 && sel == &s_sel && *sel != was)
		apply(ent(s_g, *sel));
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (s_msg[0] && (int32_t)(gAppsUptimeMs - s_msg_until) >= 0) {
		s_msg[0] = 0;
		draw(false);
	}
	if (full)
		draw(true);
	return APPS_STAY;
}

USER_APP_FULL("OK FREQS", enter, key, tick, leave, false, true,
	"UP/DN  VYBER\nMENU  OTEVRIT/ULOZIT\nPTT  VYSILAT ZDE\n1-7  SKUPINA\n0-9  RADEK SKUPINY\nEXIT  ZPET\n"
	"VYBRANY RADEK HRAJE\nU PREVADECE POSUN\n I TON", busy);
