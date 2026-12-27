// WEB DEMO: the smallest app with a web page of its own (web/main.ts). What the page sends shows on the radio, and
// MENU on the radio shows on the page. https://github.com/MegaTheLEGEND/Open-UV5R-Mini docs/WEB-APPS.md
#include "app/userapp.h"
#include "app/monitor.h"

static char s_text[22];                  /* the last line from the page */
static bool s_new;

/* "!app ..." from the page. Answer with MON_Line("@...") lines; true: "@ok", false: "@err" */
static bool mon(const char *args)
{
	unsigned i = 0;

	for (; i + 1u < sizeof s_text && args[i]; i++)
		s_text[i] = args[i];
	s_text[i] = 0;
	s_new = true;
	MON_Line("@shown");
	return true;
}

static void draw(bool full)
{
	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("WEB DEMO", "");
		UI_PrintString("FROM THE PAGE:", 2, 26, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("MENU  SAY HELLO", 2, 112, COLOR_DIM, COLOR_BG, 1);
	}
	UI_PrintPadded(s_text, 2, 44, COLOR_TEXT, COLOR_BG, 21);
}

static void enter(void)
{
	s_text[0] = 0;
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
	if (k == KEY_ACT_MENU)
		MON_Event("msg", "Hello from the radio");
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	if (full || s_new) {
		s_new = false;
		draw(full);
	}
	return APPS_STAY;
}

USER_APP("WEB DEMO", enter, key, tick, leave,
	"TYPE ON THE PAGE\nMENU  SAY HELLO\nEXIT  LEAVE");
