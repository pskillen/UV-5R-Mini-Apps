// DECK: the radio run from a full screen page (web/). The page shows the frequency and the signal and tunes; the radio
// receives as usual, and PTT transmits on what is shown. The page cannot transmit.
#include "app/userapp.h"
#include "app/keys.h"
#include "app/monitor.h"
#include "radio/radio.h"
#include "store/channels.h"
#include "ui/screen_main.h"

#define LIST_MAX 8                       /* channels in one answer */

static bool s_draw;

static const char *number(const char *a, uint32_t *v)
{
	uint32_t n = 0;

	while (*a == ' ')
		a++;
	if (*a < '0' || *a > '9')
		return 0;
	while (*a >= '0' && *a <= '9' && n < 200000000u)
		n = n * 10u + (uint32_t)(*a++ - '0');
	*v = n;
	return a;
}

static char *put(char *o, const char *s)
{
	while (*s)
		*o++ = *s++;
	return o;
}

static char *num(char *o, int v)
{
	*o++ = ' ';
	return APPS_PutInt(o, v);
}

/* "@s FREQ RSSI CHANNEL SQUELCH NARROW MOD POWER STATE SIDE NAME" */
static void status(void)
{
	const Vfo_t *v = APP_Vfo();
	char b[64], *o = put(b, "@s");
	const char *n = APP_ChannelName();

	o = num(o, (int)v->freq);
	o = num(o, RADIO_Rssi());
	o = num(o, APP_Channel());
	o = num(o, v->squelch);
	o = num(o, v->narrow);
	o = num(o, (int)v->mod);
	o = num(o, v->power);
	o = num(o, RADIO_State() == RADIO_TX ? 2 : RADIO_Carrier() ? 1 : 0);
	*o++ = ' ';
	*o++ = APP_Side();
	*o++ = ' ';
	while (n && *n && o < b + sizeof b - 1)
		*o++ = *n++;
	*o = 0;
	MON_Line(b);
}

/* "@c NUMBER FREQ NAME" for the filled channels from `from`, then "@more NEXT" if there are more */
static void list(int from)
{
	Channel_t c;
	char b[48];
	int n = CHANNEL_Next(from - 1, +1);

	for (int i = 0; i < LIST_MAX && n >= from; i++, from = n + 1, n = CHANNEL_Next(n, +1)) {
		char *o;

		if (!CHANNEL_Load((uint16_t)n, &c))
			continue;
		o = num(put(b, "@c"), n);
		o = num(o, (int)c.rx);
		*o++ = ' ';
		o = put(o, c.name);
		*o = 0;
		MON_Line(b);
	}
	if (n >= from) {
		*num(put(b, "@more"), n) = 0;
		MON_Line(b);
	}
}

/* "!app ..." from the page */
static bool mon(const char *a)
{
	uint32_t v = 0;
	char cmd = *a;
	bool has;

	if (!cmd)
		return false;
	has = number(a + 1, &v) != 0;
	if (cmd == 's') {
		status();
		return true;
	}
	if (cmd == 'l') {
		list((int)v);
		return true;
	}
	if (RADIO_State() == RADIO_TX)
		return false;                    /* nothing is changed while transmitting */
	APP_OwnSide();
	if (cmd == 'f' && has) {
		if (!APP_TuneFreq(v))
			return false;
	} else if (cmd == 'c' && has) {
		if (!APP_TuneChannel((int)v))
			return false;
	} else if (cmd == 'u' || cmd == 'd')
		APP_Step(cmd == 'u' ? 1 : -1);
	else if (cmd == 'm')
		APP_SetChannelMode(!APP_ChannelMode());
	else if (cmd == 'q' && has && v <= 9u) {
		gVfo.squelch = (uint8_t)v;
		RADIO_Apply();
	} else if (cmd == 'w' && has) {
		gVfo.narrow = v != 0u;
		RADIO_Apply();
	} else
		return false;
	s_draw = true;
	status();
	return true;
}

static void draw(bool full)
{
	char f[16];

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("DECK", "");
		UI_PrintString("RUN FROM THE PAGE", 2, 84, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("UP/DN TUNE  EXIT", 2, 112, COLOR_DIM, COLOR_BG, 1);
	}
	UI_FormatFreq(f, APP_Vfo()->freq);
	UI_PrintPadded(f, 8, 40, COLOR_TEXT, COLOR_BG, 12);
	UI_PrintPadded(APP_ChannelName(), 8, 56, COLOR_INFO, COLOR_BG, 16);
}

static void enter(void)
{
	s_draw = true;
	gMonApp = mon;
}

static void leave(void)
{
	gMonApp = 0;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		APP_OwnSide();
		APP_Step(k == KEY_ACT_UP ? 1 : -1);
		s_draw = true;
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full || s_draw) {
		s_draw = false;
		draw(full);
	}
	return APPS_STAY;
}

USER_APP("DECK", enter, key, tick, leave,
	"OPEN THE WEB PAGE\nUP/DN  TUNE\nPTT  TALK\nEXIT  LEAVE");
