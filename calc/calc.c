// CALC: a calculator with eight digits. As on the PortaPack and the Flipper.
#include "app/userapp.h"

static double  s_acc;
static char    s_in[12];         // what is being typed
static uint8_t s_n;
static char    s_op;             // waiting: + - X /
static bool    s_err, s_redraw, s_have;

static void clear(void)
{
	s_acc = 0;
	s_n = 0;
	s_in[0] = 0;
	s_op = 0;
	s_err = s_have = false;
}
static void enter(void)
{
	clear();
	s_redraw = true;
}
static void leave(void) { }

static double typed(void)
{
	int v = 0, scale = 0;

	for (int i = 0; i < s_n; i++) {
		if (s_in[i] == '.')
			scale = 1;
		else {
			v = v * 10 + (s_in[i] - '0');
			scale *= 10;
		}
	}
	return scale ? (double)v / scale : v;
}

static void apply(void)
{
	double v = typed();

	if (!s_n)
		return;
	if (!s_op || !s_have)
		s_acc = v;
	else if (s_op == '+')
		s_acc += v;
	else if (s_op == '-')
		s_acc -= v;
	else if (s_op == 'X')
		s_acc *= v;
	else if (v == 0)
		s_err = true;
	else
		s_acc /= v;
	if (s_acc > 99999999.0 || s_acc < -99999999.0)
		s_err = true;
	s_have = true;
	s_n = 0;
	s_in[0] = 0;
}

// eight digits: 1234.5678, no zeros at the end
static void show(char *o, double v)
{
	uint32_t whole, part, ten = 1;
	int places = 7;

	if (v < 0) {
		*o++ = '-';
		v = -v;
	}
	whole = (uint32_t)v;
	for (uint32_t t = whole; t >= 10 && places; t /= 10)
		places--;
	for (int i = 0; i < places; i++)
		ten *= 10;
	part = (uint32_t)((v - whole) * ten + 0.5);
	if (part >= ten) {
		part -= ten;
		whole++;
	}
	o = PutInt(o, (int)whole);
	if (!part)
		return;
	*o++ = '.';
	while (part) {
		ten /= 10;
		*o++ = (char)('0' + part / ten);
		part %= ten;
	}
	*o = 0;
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);
	char op = k == KEY_ACT_UP ? '+' : k == KEY_ACT_DOWN ? '-' : k == KEY_VM ? 'X' : k == KEY_AB ? '/' : 0;

	s_redraw = true;
	if (k == KEY_ACT_EXIT) {
		if (!s_n && !s_have && !s_err)
			return APPS_EXIT;
		if (s_n && !s_err)
			s_in[--s_n] = 0;
		else
			clear();
		return APPS_STAY;
	}
	if (s_err)
		clear();
	if (d >= 0 || k == KEY_STAR) {
		bool dot = false;
		for (int i = 0; i < s_n; i++)
			dot |= s_in[i] == '.';
		if (s_n >= 9 || (k == KEY_STAR && dot))
			return APPS_STAY;
		if (!s_op)
			s_have = false;                             // a new sum
		if (k == KEY_STAR && !s_n)
			s_in[s_n++] = '0';
		s_in[s_n++] = d >= 0 ? (char)('0' + d) : '.';
		s_in[s_n] = 0;
	} else if (op) {
		apply();
		s_op = op;
		if (!s_have)
			s_have = true;                              // from 0
	} else if (k == KEY_ACT_MENU) {
		apply();
		s_op = 0;
	} else if (k == KEY_HASH)
		clear();
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	char b[24];

	if (full) {
		Clear("CALC", "");
		Print(4, "UP +     DOWN -", COLOR_DIM);
		Print(5, "V/M X    A/B /", COLOR_DIM);
		Print(6, "* .  MENU =  # CLEAR", COLOR_DIM);

		Print(9, "EXIT BACK, LEAVE", COLOR_DIM);
	}
	if (full || s_redraw) {
		s_redraw = false;
		ST7735S_FillRect(0, 18, LCD_WIDTH, 34, COLOR_BG);
		if (s_err)
			Put(b, "ERROR");
		else if (s_n)
			Put(b, s_in);
		else
			show(b, s_acc);
		PrintBig(20, b, s_err ? COLOR_TX : COLOR_TEXT);
		b[0] = s_op ? s_op : ' ';
		b[1] = 0;
		UI_PrintString(b, 4, 42, COLOR_ACCENT, COLOR_BG, 1);
	}
	return APPS_STAY;
}

USER_APP("CALC", enter, key, tick, leave, "UP  +\nDOWN  -\nV/M  X\nA/B  /\n*  POINT\nMENU  =\n#  CLEAR\nEXIT  BACK/LEAVE");
