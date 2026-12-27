/* Open-UV5R-Mini: HAM REF (ENABLE_APP_HAMREF): the phonetic alphabet, Q codes, RST reports and Morse signs to look up.
 *
 * Keys: UP / DOWN a line, * and # the section, 1-4 the same, EXIT back. */
#include "app/userapp.h"
#include "app/keys.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/status.h"
#include "ui/theme.h"

#define LINES 10

static const struct { char name[10]; const char *text; } PAGE[4] = {
	{ "ALPHABET", "A ALFA\nB BRAVO\nC CHARLIE\nD DELTA\nE ECHO\nF FOXTROT\nG GOLF\nH HOTEL\nI INDIA\nJ JULIETT\nK KILO\n"
	              "L LIMA\nM MIKE\nN NOVEMBER\nO OSCAR\nP PAPA\nQ QUEBEC\nR ROMEO\nS SIERRA\nT TANGO\nU UNIFORM\n"
	              "V VICTOR\nW WHISKEY\nX X-RAY\nY YANKEE\nZ ZULU" },
	{ "Q CODES", "QRG EXACT FREQUENCY\nQRL BUSY\nQRM INTERFERENCE\nQRN STATIC\nQRO MORE POWER\nQRP LESS POWER\n"
	             "QRQ SEND FASTER\nQRS SEND SLOWER\nQRT STOP SENDING\nQRU NOTHING FOR YOU\nQRV READY\nQRX WAIT\n"
	             "QRZ WHO IS CALLING\nQSB FADING\nQSL RECEIVED\nQSO CONTACT\nQSP RELAY\nQSY CHANGE FREQUENCY\nQTH LOCATION\nQTR TIME" },
	{ "RST", "R READABILITY\n 1 UNREADABLE\n 2 A WORD NOW AND THEN\n 3 WITH DIFFICULTY\n 4 NEARLY PERFECT\n 5 PERFECT\n"
	         "S STRENGTH\n 1 BARELY THERE\n 3 WEAK\n 5 FAIRLY GOOD\n 7 STRONG\n 9 VERY STRONG\n"
	         "T TONE (MORSE)\n 1 ROUGH\n 5 TRACE OF RIPPLE\n 9 PURE" },
	{ "MORSE", "A .-     N -.\nB -...   O ---\nC -.-.   P .--.\nD -..    Q --.-\nE .      R .-.\nF ..-.   S ...\n"
	           "G --.    T -\nH ....   U ..-\nI ..     V ...-\nJ .---   W .--\nK -.-    X -..-\nL .-..   Y -.--\nM --     Z --..\n"
	           "1 .----  6 -....\n2 ..---  7 --...\n3 ...--  8 ---..\n4 ....-  9 ----.\n5 .....  0 -----\n"
	           "? ..--.. / -..-.\nAR .-.-. END\nSK ...-.- OVER AND OUT\nBT -...- BREAK\nK -.- GO AHEAD" },
};

static uint8_t s_page, s_line;

static int count(void)
{
	int n = 1;

	for (const char *p = PAGE[s_page].text; *p; p++)
		n += *p == '\n';
	return n;
}

static void draw(bool full)
{
	const char *p = PAGE[s_page].text;
	int n = count(), bar;
	char b[22];

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("HAM REF", "");
		UI_PrintString("* #  SECTION", 2, 119, COLOR_DIM, COLOR_BG, 1);
	}
	UI_TitleRight(PAGE[s_page].name, COLOR_INFO);
	for (int i = 0; i < s_line; i++) {
		while (*p != '\n')
			p++;
		p++;
	}
	for (int r = 0; r < LINES; r++) {
		int k = 0;
		while (*p && *p != '\n') {
			if (k < 21)
				b[k++] = *p;
			p++;
		}
		if (*p)
			p++;
		b[k] = 0;
		UI_PrintPadded(b, 2, (uint8_t)(15 + r * 10), b[0] == ' ' ? COLOR_DIM : COLOR_TEXT, COLOR_BG, 20);
	}
	bar = n > LINES ? 100 * LINES / n : 100;
	ST7735S_FillRect(125, 14, 2, 100, COLOR_FAINT);
	ST7735S_FillRect(125, (uint8_t)(14 + (n > LINES ? s_line * (100 - bar) / (n - LINES) : 0)), 2, (uint8_t)bar, COLOR_ACCENT);
}

static void enter(void) {}
static void leave(void) {}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k), n = s_page;

	if (k == KEY_ACT_EXIT)
		return APPS_EXIT;
	if (k == KEY_ACT_UP && s_line)
		s_line--;
	else if (k == KEY_ACT_DOWN && s_line + LINES < count())
		s_line++;
	else if (k == KEY_STAR)
		n = (n + 3) % 4;
	else if (k == KEY_HASH)
		n = (n + 1) % 4;
	else if (d >= 1 && d <= 4)
		n = d - 1;
	if (n != s_page) {
		s_page = (uint8_t)n;
		s_line = 0;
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

USER_APP_FULL("HAM REF", enter, key, tick, leave, false, false,
	"UP/DN  SCROLL\n* #  SECTION\n1-4  SECTION\nEXIT  LEAVE", 0);
