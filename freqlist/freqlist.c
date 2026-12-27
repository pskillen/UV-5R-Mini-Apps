/* Open-UV5R-Mini: FREQ LIST (ENABLE_APP_FREQLIST): frequencies worth having at hand, for receiving and for tuning the
 * VFO there. Calling frequencies, APRS, satellites, marine, air, weather, licence-free.
 *
 * Keys: UP / DOWN, MENU tunes the VFO to it, EXIT back. Tuning changes nothing about where transmitting is allowed. */
#include "app/userapp.h"
#include "app/keys.h"
#include "ui/screen_main.h"
#include "ui/screen_menu.h"

static const struct { uint32_t f; char name[18]; } LIST[] = {
	{  2718500u, "CB 19" },
	{  2960000u, "10M FM CALL" },
	{  5012500u, "6M SSB CALL" },
	{  5252500u, "6M FM CALL US" },
	{ 12150000u, "AIR GUARD (AM)" },
	{ 12275000u, "AIR-AIR US (AM)" },
	{ 14439000u, "APRS N. AMERICA" },
	{ 14480000u, "APRS EUROPE" },
	{ 14550000u, "2M CALL EUROPE" },
	{ 14580000u, "ISS VOICE" },
	{ 14582500u, "ISS PACKET" },
	{ 14652000u, "2M CALL US" },
	{ 15182000u, "MURS 1" },
	{ 15457000u, "MURS 4 BLUE DOT" },
	{ 15460000u, "MURS 5 GREEN DOT" },
	{ 15680000u, "MARINE 16" },
	{ 16197500u, "SHIP AIS 1" },
	{ 16202500u, "SHIP AIS 2" },
	{ 16255000u, "WEATHER WX1" },
	{ 22350000u, "1.25M CALL US" },
	{ 43350000u, "70CM CALL EUROPE" },
	{ 43780000u, "ISS REPEATER DOWN" },
	{ 44600000u, "70CM CALL US" },
	{ 44600625u, "PMR446 1" },
	{ 46256250u, "FRS / GMRS 1" },
	{ 46267500u, "GMRS 20" },
};
#define N ((int)(sizeof LIST / sizeof LIST[0]))

static uint8_t s_sel, s_top;

static void draw(bool full)
{
	UiMenu_t m;
	char v[16], *p;

	for (int i = 0; i < UI_MENU_ROWS; i++) {
		m.name[i] = s_top + i < N ? LIST[s_top + i].name : 0;
		m.right[i] = 0;
		m.num[i] = 0;
		m.hidden[i] = false;
	}
	m.note = 0;
	m.warn = false;
	m.title = "FREQ LIST";
	m.edit = m.corner_warn = false;
	m.cursor = -1;
	m.count = N;
	m.sel = s_sel;
	m.top = s_top;
	p = APPS_PutInt(m.corner, s_sel + 1);
	*p++ = '/';
	APPS_PutInt(p, N);
	UI_FormatFreq(v, LIST[s_sel].f);
	m.value = v;
	UI_MenuDraw(&m, full);
}

static void enter(void) {}
static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_MENU) {
		gAppsTune = LIST[s_sel].f;
		return APPS_TUNE;
	}
	if (k == KEY_ACT_UP)
		s_sel = s_sel ? (uint8_t)(s_sel - 1) : N - 1;
	else if (k == KEY_ACT_DOWN)
		s_sel = s_sel + 1 < N ? (uint8_t)(s_sel + 1) : 0;
	else
		return APPS_STAY;
	if (s_sel < s_top)
		s_top = s_sel;
	if (s_sel >= s_top + UI_MENU_ROWS)
		s_top = (uint8_t)(s_sel - UI_MENU_ROWS + 1);
	draw(false);
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full)
		draw(true);
	return APPS_STAY;
}

USER_APP_FULL("FREQ LIST", enter, key, tick, leave, false, false,
	"UP/DN  CHOOSE\nMENU  TUNE THE VFO\nEXIT  LEAVE", 0);
