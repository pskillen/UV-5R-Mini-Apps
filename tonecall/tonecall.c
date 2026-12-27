// TONECALL: opens repeaters with a tone burst, 1000, 1450, 1750 or 2100 Hz. After the tone keys of RT-890 and UV-K5 firmwares.
#include "app/userapp.h"

static const uint16_t HZ[4] = { 1000, 1450, 1750, 2100 };   // RADIO_TxTone codes 17 to 20
#define BURST 1000                                          // ms on the air
#define LEAD 200                                            // ms of carrier first

static uint8_t     s_tone = 2;
static bool        s_on, s_sound, s_redraw;
static uint32_t    s_t0;
static const char *s_why;

static void stop(void)
{
	if (s_on) {
		s_on = s_sound = false;
		RADIO_TxToneOff();
		RADIO_EndTx();
	}
	s_redraw = true;
}

static void enter(void)
{
	s_tone = 2;
	s_why = "";
	s_redraw = true;
}
static void leave(void) { stop(); }

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (s_on) {                                         // any key ends it
		stop();
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (d >= 1 && d <= 4)
		s_tone = (uint8_t)(d - 1);
	else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
		APP_Step(k == KEY_ACT_UP ? 1 : -1);
	else if (k == KEY_ACT_MENU) {
		s_why = "";
		APP_OwnSide();
		if (RADIO_State() == RADIO_RX_OPEN)
			s_why = "BUSY";
		else if (RADIO_StartTx()) {
			s_on = true;
			s_t0 = gAppsUptimeMs;
		} else {
			s_why = RADIO_TxRefusal();
			if (!s_why)
				s_why = "TX REFUSED";
		}
	}
	s_redraw = true;
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	char b[22], *o;

	if (s_on) {
		if (RADIO_State() != RADIO_TX) {                // the time-out timer ended it
			s_on = s_sound = false;
			s_why = "TX ENDED";
			s_redraw = true;
		} else if (!s_sound && gAppsUptimeMs - s_t0 >= LEAD) {
			s_sound = true;
			(void)RADIO_TxTone((uint8_t)(17 + s_tone), true);
		} else if (gAppsUptimeMs - s_t0 >= LEAD + BURST)
			stop();
	}
	if (full)
		Clear("TONECALL", "");
	if (full || s_redraw) {
		s_redraw = false;
		APPS_FormatMhz(b, APP_Vfo()->freq);
		Print(0, b, COLOR_INFO);
		for (int i = 0; i < 4; i++) {
			o = PutInt(b, i + 1);
			o = Put(o, i == s_tone ? " > " : "   ");
			Put(PutInt(o, HZ[i]), " HZ");
			Print(2 + i, b, i == s_tone ? COLOR_ACCENT : COLOR_DIM);
		}
		Print(7, s_on ? "ON AIR" : s_why, s_on ? COLOR_TX : COLOR_WARN);
		Print(9, s_on ? "ANY KEY STOPS" : "MENU SEND  1-4 TONE", COLOR_DIM);
	}
	return APPS_STAY;
}

USER_APP("TONECALL", enter, key, tick, leave, "1-4  TONE\nMENU  SEND 1 SECOND\nUP/DN  TUNE\nANY KEY STOPS\nEXIT  LEAVE");
