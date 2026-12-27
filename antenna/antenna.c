// ANTENNA: how long an antenna for a frequency is, in wire, coax or free space.

/* ANTENNA: how long an antenna for a frequency is. Opens on the VFO's frequency.
 *
 * Wavelength = 299 792 458 m/s / frequency, times the velocity factor: 95 % for wire, 66 % for solid coax, 100 % free
 * space.
 *
 * Keys: digits a frequency (MHz, then kHz; MENU takes fewer), * the factor, EXIT back. */
#include "app/userapp.h"

static uint32_t s_khz, s_typed;
static uint8_t  s_n, s_vf;

static const uint8_t VF[3] = { 95, 66, 100 };

/* one line: the name, centimetres, inches */
static void line(uint8_t y, const char *name, uint32_t num, uint32_t den)
{
	char b[24], *o;
	uint32_t mm = 299792458u / s_khz * VF[s_vf] / 100u * num / den, in = mm * 100u / 254u;

	o = APPS_PutInt(b, (int)(mm / 10u));
	*o++ = '.';
	*o++ = (char)('0' + mm % 10u);
	*o++ = 'c';
	*o++ = 'm';
	*o++ = ' ';
	*o++ = ' ';
	o = APPS_PutInt(o, (int)(in / 10u));
	*o++ = '.';
	*o++ = (char)('0' + in % 10u);
	*o++ = 'i';
	*o++ = 'n';
	*o = 0;
	UI_PrintString(name, 2, y, COLOR_INFO, COLOR_BG, 1);
	UI_PrintPadded(b, 2, (uint8_t)(y + 9u), COLOR_TEXT, COLOR_BG, 21);
}

static void draw(bool full)
{
	char b[24], *o = b;

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("ANTENNA", "");
		UI_PrintString("0-9 MHZ   * FACTOR", 2, 118, COLOR_DIM, COLOR_BG, 1);
	}
	if (s_n) {
		uint32_t v = s_typed;
		for (int k = 0; k < 7; k++)
			b[k] = k == 3 ? '.' : '_';
		for (int k = s_n - 1; k >= 0; k--, v /= 10u)
			b[k < 3 ? k : k + 1] = (char)('0' + v % 10u);
		b[7] = 0;
	} else
		o = APPS_FormatMhz(b, s_khz * 100u), *o = 0;
	UI_PrintString("        ", 2, 15, COLOR_TEXT, COLOR_BG, 2);
	UI_PrintString(b, 2, 15, s_n ? COLOR_WARN : COLOR_TEXT, COLOR_BG, 2);
	o = APPS_PutInt(b, VF[s_vf]);
	*o++ = '%';
	*o = 0;
	UI_PrintPadded(b, 102, 20, COLOR_DIM, COLOR_BG, 4);
	line(36, "QUARTER WAVE", 1, 4);
	line(56, "HALF WAVE, DIPOLE", 1, 2);
	line(76, "5/8 WAVE", 5, 8);
	line(96, "FULL WAVE, LOOP", 1, 1);
}

static void enter(void)
{
	s_khz = gVfo.freq / 100u;
	if (s_khz < 1000u)
		s_khz = 1000u;
}

static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (d >= 0 && s_n < 6u) {
		s_typed = s_n ? s_typed * 10u + (uint32_t)d : (uint32_t)d;
		s_n++;
	} else if (k == KEY_ACT_EXIT) {
		if (!s_n)
			return APPS_EXIT;
		s_n = 0;
	} else if (k == KEY_STAR)
		s_vf = (uint8_t)((s_vf + 1u) % 3u);
	if (s_n && (s_n == 6u || k == KEY_ACT_MENU)) {
		for (; s_n < 6u; s_n++)
			s_typed *= 10u;
		if (s_typed >= 1000u)
			s_khz = s_typed;
		s_n = 0;
	}
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full)
		draw(true);
	return APPS_STAY;
}

USER_APP("ANTENNA", enter, key, tick, leave,
	"0-9  FREQUENCY\nMHZ THEN KHZ\n*  WIRE 95%\nCOAX 66%\nFREE SPACE 100%\nMENU  USE IT\nEXIT  LEAVE");
