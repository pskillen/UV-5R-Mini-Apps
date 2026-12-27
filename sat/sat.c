// SAT: hear FM satellites with the Doppler shift followed through the pass. After the Doppler firmware for the UV-K5. Receive only.
#include "app/userapp.h"

// Press MENU as the satellite rises: the rest of the pass is worked out from its height and how high it will get. Pass
// times and that elevation come from a phone or a web page: the radio has no clock and no orbits.
static const struct { char name[10]; uint32_t down, up; uint16_t tone, km; } SAT[] = {   // 10 Hz; tone 0.1 Hz
	{ "ISS FM",   43780000u, 14599000u,  670, 420 },
	{ "ISS APRS", 14582500u,         0,    0, 420 },
	{ "SO-50",    43679500u, 14585000u,  670, 690 },
	{ "AO-123",   43540000u, 14585000u,  670, 520 },
	{ "PO-101",   14590000u, 43750000u, 1413, 600 },
};
#define SATS ((int)(sizeof SAT / sizeof SAT[0]))
#define RE 6371.0f               // km
#define PI 3.14159265f

static uint8_t  s_sat, s_el;     // s_el: highest elevation in degrees
static bool     s_run, s_redraw;
static uint32_t s_t0, s_next, s_heard;
static int32_t  s_shift;         // 10 Hz
static uint16_t s_level;

static float sinf_(float x)
{
	float x2;

	while (x > PI)
		x -= 2 * PI;
	while (x < -PI)
		x += 2 * PI;
	if (x > PI / 2)
		x = PI - x;
	else if (x < -PI / 2)
		x = -PI - x;
	x2 = x * x;
	return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72))));
}
static float cosf_(float x) { return sinf_(x + PI / 2); }
static float sqrtf_(float v)
{
	float r = v > 1 ? v : 1;

	for (int i = 0; i < 24; i++)
		r = (r + v / r) / 2;
	return r;
}
// the angle whose cosine is c, 0 to pi / 2
static float acosf_(float c)
{
	float lo = 0, hi = PI / 2;

	for (int i = 0; i < 24; i++) {
		float m = (lo + hi) / 2;
		if (cosf_(m) > c)
			lo = m;
		else
			hi = m;
	}
	return (lo + hi) / 2;
}

// the pass: half its length in seconds; the shift of the downlink (10 Hz) and the elevation, t seconds from the middle
static float half_pass(float *near_, float *w)
{
	float r = RE + SAT[s_sat].km, el = s_el * PI / 180;
	float n = acosf_(RE / r * cosf_(el)) - el;         // how far from us its track goes by, at the Earth's centre

	*near_ = cosf_(n < 0 ? 0 : n);
	*w = sqrtf_(398600.0f / r) / r;                    // rad/s
	return acosf_(RE / r / *near_) / *w;
}
static int32_t shift(float t, float nr, float w, int *el)
{
	float r = RE + SAT[s_sat].km, c = nr * cosf_(w * t);
	float d = sqrtf_(RE * RE + r * r - 2 * RE * r * c);
	float v = RE * r * nr * sinf_(w * t) * w / d;      // km/s, away from us
	float s = (r * c - RE) / d;                        // sine of the elevation

	*el = s <= 0 ? 0 : (int)((PI / 2 - acosf_(s)) * 180 / PI + 0.5f);
	return (int32_t)(-v / 299792.458f * (float)SAT[s_sat].down);
}

static void listen(uint32_t f)
{
	f = (f + 50u) / 100u * 100u;                       // 1 kHz is near enough for FM
	if (f != s_heard) {
		s_heard = f;
		RADIO_ProbeListen(f);
	}
}

static void enter(void)
{
	RADIO_ProbeBegin();
	s_el = 45;
	s_run = false;
	s_heard = 0;
	s_redraw = true;
}

static void leave(void)
{
	RADIO_ProbeListen(0);
	RADIO_ProbeEnd();
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) {
		if (!s_run)
			return APPS_EXIT;
		s_run = false;
	} else if (k == KEY_ACT_MENU) {
		s_run = !s_run;
		s_t0 = gAppsUptimeMs;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (!s_run)
			s_sat = (uint8_t)((s_sat + (k == KEY_ACT_UP ? 1 : SATS - 1)) % SATS);
	} else if (k == KEY_HASH && s_el < 90)
		s_el += 5;
	else if (k == KEY_STAR && s_el > 10)
		s_el -= 5;
	else if (k == KEY_3)                               // it rose later, it rose earlier
		s_t0 += 5000;
	else if (k == KEY_1)
		s_t0 -= 5000;
	s_next = 0;
	s_redraw = true;
	return APPS_STAY;
}

static char *clock(char *o, int s)
{
	o = PutInt(o, s / 60);
	o = Put(o, ":");
	if (s % 60 < 10)
		o = Put(o, "0");
	return PutInt(o, s % 60);
}

static AppsResult_t tick(bool full)
{
	char b[22], *o;
	float nr, w, hp;
	int el = 0, left = 0;

	if (full)
		Clear("SAT", "RX ONLY");
	if (gAppsUptimeMs < s_next && !full && !s_redraw)
		return APPS_STAY;
	s_next = gAppsUptimeMs + 500;
	s_redraw = false;
	hp = half_pass(&nr, &w);
	s_shift = 0;
	if (s_run) {
		float t = (float)(int32_t)(gAppsUptimeMs - s_t0) / 1000.0f;
		if (t < 0)
			t = 0;
		left = (int)(2 * hp - t);
		if (left <= 0) {
			s_run = false;
			RADIO_Beep(800, 200);
		} else
			s_shift = shift(t - hp, nr, w, &el);
	} else
		s_shift = shift(-hp, nr, w, &el);          // where it will come up
	listen((uint32_t)((int32_t)SAT[s_sat].down + s_shift));
	s_level = RADIO_ProbeLevel();
	PrintBig(16, SAT[s_sat].name, COLOR_ACCENT);
	UI_PrintPadded("", 2, 32, COLOR_DIM, COLOR_BG, 21);
	APPS_FormatMhz(b, s_heard);
	UI_PrintString(b, 4, 40, s_run ? COLOR_RX : COLOR_TEXT, COLOR_BG, 2);
	o = Put(b, "DOPPLER ");
	if (s_shift >= 0)
		o = Put(o, "+");
	Put(PutInt(o, (int)(s_shift / 100)), " KHZ");
	Print(4, b, COLOR_INFO);
	if (s_run) {
		o = PutInt(Put(b, "EL "), el);
		o = Put(o, "   LEFT ");
		clock(o, left);
	} else {
		o = PutInt(Put(b, "HIGHEST "), s_el);
		o = Put(o, "   ");
		clock(o, (int)(2 * hp));
	}
	Print(5, b, COLOR_TEXT);
	if (SAT[s_sat].up) {
		o = APPS_FormatMhz(Put(b, "UP "), SAT[s_sat].up);
		o = Put(o, " T");
		o = PutInt(o, SAT[s_sat].tone / 10);
		o = Put(o, ".");
		PutInt(o, SAT[s_sat].tone % 10);
	} else
		b[0] = 0;
	Print(6, b, COLOR_DIM);
	Put(PutInt(b, (int)s_level / 2 - 160), " DBM");
	Print(7, b, COLOR_DIM);
	Print(8, s_run ? "1/3 EARLIER/LATER" : "* # HIGHEST  UP/DN", COLOR_DIM);
	Print(9, s_run ? "MENU STOP" : "MENU AS IT RISES", COLOR_DIM);
	return APPS_STAY;
}

USER_APP("SAT", enter, key, tick, leave, "UP/DN  SATELLITE\n* #  HIGHEST ANGLE\nMENU  IT RISES NOW\n1  5 S EARLIER\n3  5 S LATER\nEXIT  STOP/LEAVE");
