/* NZ RPTRS v1.2 for Open-UV5R-Mini: just tune.
 * UP/DOWN step through NZ repeaters (Auckland first); each step tunes the radio live,
 * repeater shift and CTCSS tone set. EXIT leaves the radio on that repeater.
 * PTT transmits there (amateur licence required). Data checked 25 Dec 2026 vs vhf.nz. */
#include "app/userapp.h"
#include "radio/radio.h"

#define APP_VERSION "1.2"
#define APP_AUTHOR  "Luna for Phillip"
#define APP_SYSTEM  "1.0.23"
#define APP_WARN    "Tuning does not make transmitting legal. Amateur bands need a licence."

typedef struct {
	uint32_t f;      /* receive, 10 Hz units */
	int16_t  off;    /* transmit - receive, kHz; 0 simplex */
	uint16_t tone;   /* CTCSS transmit, 0.1 Hz; 0 none */
	bool     rx;     /* listen only */
	char     name[20];
} Ent_t;

static const Ent_t LIST[] = {
	{ 14690000u, -600, 0, false, "AKL 690 BOMBAY" },
	{ 14662500u, -600, 0, false, "AKL 6625 KLONDYKE" },
	{ 14670000u, -600, 0, false, "AKL 670 IRLP" },
	{ 14577500u, -600, 0, false, "AKL 5775 MUSICK" },
	{ 14705000u,  600, 0, false, "MEREMERE 705" },
	{ 14695000u, -600, 0, false, "WAIKATO 695" },
	{ 43987500u, -5000, 0, false, "AKL NAT SYS 9875" },
	{ 43850000u, -5000, 0, false, "AKL 850 NTH HEAD" },
	{ 43857500u, -5000, 0, false, "AKL 8575 MEADOWBK" },
	{ 43860000u, -5000, 0, false, "HUNUA 860" },
	{ 43880000u, -5000, 0, false, "MEREMERE 880" },
	{ 43947500u, -5000, 0, false, "WAIHEKE 9475" },
	{ 43977500u, -5000, 0, false, "ARDMORE 9775" },
	{ 43992500u, -5000, 0, false, "WHANGAREI NAT" },
	{ 43997500u, -5000, 0, false, "HAMILTON NAT" },
	{ 43485000u,  5000, 0, false, "KAIMAI NAT" },
	{ 43987500u, -5000, 1230, false, "CHRISTCHURCH NAT" },
	{ 43992500u, -5000, 0, false, "DUNEDIN NAT" },
	{ 14650000u, 0, 0, false, "2M CALL 146.500" },
	{ 43350000u, 0, 0, false, "70CM CALL 433.500" },
	{ 14457500u, 0, 0, false, "APRS 144.575" },
	{ 43780000u, 0, 0, true,  "ISS RPTR DOWN" },
	{ 14580000u, 0, 0, true,  "ISS VOICE DOWN" },
};
#define N ((int)(sizeof LIST / sizeof LIST[0]))

static int  s_i;
static bool s_redraw;

static void tune(void)
{
	const Ent_t *e = &LIST[s_i];

	gVfo.freq = e->f;
	gVfo.tx_freq = e->off ? (uint32_t)((int32_t)e->f + (int32_t)e->off * 100) : 0;
	gVfo.rx_only = e->rx;
	gVfo.mod = MOD_AUTO;
	gVfo.narrow = false;
	gVfo.rx_tone = 0;
	gVfo.tx_tone = e->off ? e->tone : 0;
	gVfo.wfm = false;
	gVfo.ptt_id = 0;
	RADIO_Apply();
	s_redraw = true;
}

static void enter(void)
{
	s_i = 0;
	APP_HoldSaves(true);
	tune();
}

static void leave(void)
{
	APP_HoldSaves(false);
}

static bool busy(void) { return true; }

static AppsResult_t key(KEY_Code_t k)
{
	if (RADIO_State() == RADIO_TX)
		return APPS_STAY;
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_UP)
		s_i = s_i ? s_i - 1 : N - 1;
	else if (k == KEY_ACT_DOWN)
		s_i = s_i + 1 < N ? s_i + 1 : 0;
	else
		return APPS_STAY;
	tune();
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	char b[22], *o;
	const Ent_t *e = &LIST[s_i];

	if (full)
		Clear("NZ RPTRS", APP_VERSION);
	if (full || s_redraw) {
		s_redraw = false;
		PrintBig(40, e->name, COLOR_ACCENT);
		o = PutInt(b, (int)(e->f / 100000u));
		*o++ = '.';
		o = PutInt(o, (int)(e->f / 100u % 1000u));
		Put(o, " MHz");
		Print(5, b, COLOR_TEXT);
		if (e->rx)
			Print(6, "LISTEN ONLY", COLOR_DIM);
		else if (e->off) {
			o = Put(b, e->off < 0 ? "SHIFT -" : "SHIFT +");
			o = PutInt(o, e->off < 0 ? -e->off : e->off);
			Put(o, " KHZ");
			Print(6, b, COLOR_DIM);
		} else
			Print(6, "SIMPLEX", COLOR_DIM);
		o = PutInt(b, s_i + 1);
		*o++ = '/';
		PutInt(o, N);
		Print(7, b, COLOR_DIM);
		Print(9, "UP/DN TUNE  EXIT", COLOR_DIM);
	}
	return APPS_STAY;
}

USER_APP_FULL("NZ RPTRS", enter, key, tick, leave, false, true,
	"UP/DN  STEP + TUNE\nEXIT   STAY TUNED\nPTT    TX HERE", busy);
