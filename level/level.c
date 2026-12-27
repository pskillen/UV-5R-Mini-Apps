// LEVEL: the signal's lowest, average and highest, and four readings kept to compare antennas or places. After Level on the PortaPack.
#include "app/userapp.h"

static int32_t  s_sum;           // of raw levels, half a dB each
static uint32_t s_n;
static int      s_lo, s_hi, s_now;
static int      s_kept[4];       // half dB, 0: none
static bool     s_redraw;
static uint32_t s_next, s_show;

static void wipe(void)
{
	s_sum = 0;
	s_n = 0;
	s_redraw = true;
}

static void enter(void) { wipe(); }
static void leave(void) { }

static int average(void) { return s_n ? (int)((s_sum + (int32_t)s_n / 2) / (int32_t)s_n) : 0; }

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (d >= 1 && d <= 4) {
		s_kept[d - 1] = average();
		RADIO_Beep(1200, 40);
	} else if (d == 0)
		for (int i = 0; i < 4; i++)
			s_kept[i] = 0;
	else if (k == KEY_ACT_MENU || k == KEY_HASH)
		wipe();
	else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		APP_Step(k == KEY_ACT_UP ? 1 : -1);
		wipe();
	}
	s_redraw = true;
	return APPS_STAY;
}

// half dB -> "-97.5"
static char *half(char *o, int v)
{
	if (v < 0) {
		*o++ = '-';
		v = -v;
	}
	o = PutInt(o, v / 2);
	return Put(o, v & 1 ? ".5" : ".0");
}

static void row(int r, const char *name, int raw, uint16_t color)
{
	char b[22];

	Put(half(Put(b, name), raw - 320), " DBM");
	Print(r, b, color);
}

static AppsResult_t tick(bool full)
{
	char b[22], *o;

	if (full)
		Clear("LEVEL", "");
	if (gAppsUptimeMs >= s_next) {
		s_next = gAppsUptimeMs + 50;
		s_now = RADIO_Rssi();
		if (s_n < 1000000u) {
			s_sum += s_now;
			if (!s_n || s_now < s_lo)
				s_lo = s_now;
			if (!s_n || s_now > s_hi)
				s_hi = s_now;
			s_n++;
		}
	}
	if (full || s_redraw || gAppsUptimeMs >= s_show) {
		s_redraw = false;
		s_show = gAppsUptimeMs + 250;
		APPS_FormatMhz(b, APP_Vfo()->freq);
		UI_TitleRight(b, COLOR_INFO);
		row(0, "NOW  ", s_now, COLOR_TEXT);
		row(1, "LOW  ", s_n ? s_lo : s_now, COLOR_DIM);
		row(2, "AVG  ", s_n ? average() : s_now, COLOR_ACCENT);
		row(3, "HIGH ", s_n ? s_hi : s_now, COLOR_DIM);
		for (int i = 0; i < 4; i++) {
			o = PutInt(b, i + 1);
			o = Put(o, "  ");
			if (!s_kept[i])
				Put(o, "-");
			else {
				o = half(o, s_kept[i] - 320);
				if (i && s_kept[0]) {
					o = Put(o, "  ");
					if (s_kept[i] >= s_kept[0])
						o = Put(o, "+");
					Put(half(o, s_kept[i] - s_kept[0]), " DB");
				}
			}
			Print(5 + i, b, s_kept[i] ? COLOR_RX : COLOR_DIM);
		}
		Print(9, "1-4 KEEP  MENU AGAIN", COLOR_DIM);
	}
	return APPS_STAY;
}

USER_APP("LEVEL", enter, key, tick, leave, "1-4  KEEP AVERAGE\n0  FORGET THEM\nMENU #  MEASURE AGAIN\nUP/DN  TUNE\nEXIT  LEAVE");
