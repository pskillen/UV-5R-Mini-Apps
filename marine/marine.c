/* Open-UV5R-Mini: MARINE (ENABLE_APP_MARINE): the VHF marine channels (ITU Radio Regulations, appendix 18), receive
 * only. The receiver is held by RADIO_Probe*, the audio always on.
 *
 * Channel n is 156.050 MHz + 50 kHz a channel (1-28) or 156.025 + 50 kHz (60-88): the ship's side. On the two-way
 * (duplex) channels the coast station is 4.6 MHz higher; = changes the side.
 *
 * Keys: two digits a channel, UP / DOWN the next, * channel 16, = ship or coast, EXIT back. PTT leaves and transmits
 * on the selected side as ever. */
#include "app/userapp.h"
#include "app/app.h"
#include "app/keys.h"
#include "driver/st7735s.h"
#include "radio/radio.h"
#include "ui/helper.h"
#include "ui/screen_main.h"
#include "ui/status.h"
#include "ui/theme.h"

static uint8_t  s_ch, s_typed, s_typed_n;
static bool     s_coast;
static uint16_t s_level, s_ms;

static bool valid(int c) { return (c >= 1 && c <= 28) || (c >= 60 && c <= 88); }
static bool duplex(int c) { return c <= 5 || c == 7 || (c >= 18 && c <= 66) || c >= 78; }

static uint32_t freq(void)
{
	uint32_t f = s_ch < 60u ? 15605000u + (s_ch - 1u) * 5000u : 15602500u + (s_ch - 60u) * 5000u;

	return s_coast && duplex(s_ch) ? f + 460000u : f;
}

static const char *what(void)
{
	switch (s_ch) {
	case 6:  return "SHIP TO SHIP, SAFETY";
	case 9:  return "CALLING (US)";
	case 13: return "BRIDGE TO BRIDGE";
	case 16: return "DISTRESS AND CALLING";
	case 22: return "COAST GUARD (US)";
	case 70: return "DIGITAL CALLING";
	case 75:
	case 76: return "GUARD FOR 16";
	case 87:
	case 88: return s_coast ? "SHIP AIS DATA" : "";
	default: return duplex(s_ch) ? "SHIP AND COAST" : "ONE FREQUENCY";
	}
}

static void draw(bool full)
{
	char b[24], *o;
	int bars;

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("MARINE", "RX ONLY");
		UI_PrintString("0-9 UP DN   CHANNEL", 2, 106, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("* 16   = SHIP/COAST", 2, 117, COLOR_DIM, COLOR_BG, 1);
	}
	b[0] = 'C';
	b[1] = 'H';
	b[2] = ' ';
	b[3] = s_typed_n ? (char)('0' + s_typed) : (char)('0' + s_ch / 10u);
	b[4] = s_typed_n ? '_' : (char)('0' + s_ch % 10u);
	b[5] = 0;
	UI_PrintString(b, 2, 17, s_typed_n ? COLOR_WARN : COLOR_ACCENT, COLOR_BG, 2);
	UI_PrintPadded(!duplex(s_ch) ? "" : s_coast ? "COAST" : "SHIP", 80, 22, COLOR_INFO, COLOR_BG, 6);
	UI_FormatFreq(b, freq());
	UI_PrintString(b, 10, 40, COLOR_TEXT, COLOR_BG, 2);
	UI_PrintPadded(what(), 2, 62, COLOR_DIM, COLOR_BG, 21);
	o = APPS_PutInt(b, (int)s_level / 2 - 160);
	for (const char *p = " DBM"; *p; )
		*o++ = *p++;
	*o = 0;
	UI_PrintPadded(b, 2, 78, COLOR_DIM, COLOR_BG, 21);
	bars = ((int)s_level / 2 - 30) * 124 / 90;
	bars = bars < 0 ? 0 : bars > 124 ? 124 : bars;
	if (bars)
		ST7735S_FillRect(2, 90, (uint8_t)bars, 8, COLOR_RX);
	if (bars < 124)
		ST7735S_FillRect((uint8_t)(2 + bars), 90, (uint8_t)(124 - bars), 8, COLOR_FAINT);
}

static void tune(void)
{
	s_typed_n = 0;
	RADIO_ProbeListen(freq());
	s_level = RADIO_ProbeLevel();
}

static void enter(void)
{
	RADIO_ProbeBegin();
	s_ch = 16;
	tune();
}

static void leave(void)
{
	RADIO_ProbeListen(0);
	RADIO_ProbeEnd();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (d >= 0) {
		if (!s_typed_n) {
			s_typed = (uint8_t)d;
			s_typed_n = 1;
		} else {
			d += s_typed * 10;
			if (valid(d))
				s_ch = (uint8_t)d;
			tune();
		}
	} else if (k == KEY_ACT_EXIT) {
		if (!s_typed_n)
			return APPS_EXIT;
		s_typed_n = 0;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		do
			s_ch = (uint8_t)((s_ch + (k == KEY_ACT_UP ? 1u : 88u)) % 89u);
		while (!valid(s_ch));
		tune();
	} else if (k == KEY_STAR) {
		s_ch = 16;
		tune();
	} else if (k == KEY_EQUALS) {
		s_coast = !s_coast;
		tune();
	}
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	bool now = (s_ms = (uint16_t)(s_ms + APP_TICK_MS)) >= 250u;

	if (now) {
		s_ms = 0;
		s_level = RADIO_ProbeLevel();
	}
	if (now || full)
		draw(full);
	return APPS_STAY;
}

USER_APP_FULL("MARINE", enter, key, tick, leave, false, false,
	"0-9  CHANNEL\nUP/DN  NEXT ONE\n*  CHANNEL 16\n=  SHIP/COAST\nEXIT  LEAVE", 0);
