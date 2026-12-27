// P25 FM: P25 through the processor's FM broadcast receiver, which gives its samples (the BK4819 gives one bit of two). Receive only.
// The FM receiver tunes 64 to 108 MHz. A signal there is heard as it is; a much higher one perhaps on the 9th or 11th harmonic of the
// oscillator, so for a typed frequency the dial frequencies where that would be are tried in turn. Shows what came through: frames,
// control channel messages, talkgroups. No voice yet: the frames are counted.
#include "app/userapp.h"
#include "platform/jl_sdk/fmrx.h"
#include "c4fm.h"

void *malloc(size_t n);
void free(void *p);

#define TRY_MS 4000u
#define DIALS  6u
static const uint16_t IF[3] = { 1875, 2143, 1500 };   // kHz, one for each of the receiver's modes (docs/RE-NOTES.md)

static uint32_t s_f, s_dial, s_at, s_next, s_last, s_voice, s_tg;
static void    *s_room;
static uint8_t  s_way, s_row, s_digits;
static bool     s_ok, s_hold, s_tried, s_enc;
static char     s_typed[8];

void C4FM_Tsbk(const uint8_t *m) { (void)m; }
void C4FM_Voice(const uint8_t *b) { (void)b; s_voice++; }
void C4FM_Lc(const uint8_t *lc)
{
	if ((lc[0] & 0x3Fu) == 0)                            // a group's call
		s_tg = (uint32_t)lc[4] << 8 | lc[5];
}
void C4FM_Es(const uint8_t *es)
{
	s_enc = es[9] != 0x80u;
}

// in the interrupt: the samples to the decoder, and to the speaker
static void tap(const volatile int32_t *x, uint32_t n, int16_t *out)
{
	C4FM_Feed(x, n);
	for (unsigned i = 0; i < 32u; i++) {
		int32_t v = 0;
		for (unsigned k = 0; k < 16u; k++)
			v += x[16u * i + k];
		v >>= 4;                                         // a broadcast is 50 000 high
		v = v > 32767 ? 32767 : v < -32767 ? -32767 : v;
		out[2u * i] = out[2u * i + 1u] = (int16_t)v;
	}
}

static bool dial(void)                                   // of this way; false: not one the receiver has
{
	uint32_t f = s_f / 100u, h = s_way & 1u ? 11u : 9u, i = IF[s_way >> 1];

	if (f <= FMRX_MAX_KHZ) {
		s_dial = f;
		return s_way == 0 && f >= FMRX_MIN_KHZ;
	}
	s_dial = (h == 9u ? (f - i + 4u) / 9u : (f + i + 5u) / 11u) + i;   // the 11th is mirrored
	return s_dial >= FMRX_MIN_KHZ && s_dial <= FMRX_MAX_KHZ;
}

static void tune(void)
{
	if (!s_ok || !s_f || !dial())
		return;
	(void)FMRX_Tune(s_dial);
	s_at = gAppsUptimeMs;
	s_last = gC4fm.nids;
	s_next = 0;
}

static void enter(void)
{
	APP_HoldSaves(true);
	APP_OwnSide();
	RADIO_ProbeBegin();                                  // the BK4819 quiet
}

static void start(void)
{
	FMRX_SetVolume(4);
	s_ok = FMRX_Open(98000, FMRX_DAC | FMRX_RX | FMRX_FAST);
	s_room = s_ok ? malloc(C4FM_ROOM) : 0;
	if (!s_room)
		s_ok = false;
	else {
		C4FM_Reset(s_room);
		FMRX_Tap(tap);
	}
}

static void leave(void)
{
	FMRX_Tap(0);
	C4FM_Reset(0);
	free(s_room);
	FMRX_Close();
	FMRX_BeepPrepare();
	RADIO_ProbeEnd();
	APP_HoldSaves(false);
}

static void way(int d)
{
	for (unsigned i = 0; i < DIALS; i++) {
		s_way = (uint8_t)((s_way + DIALS + (unsigned)d) % DIALS);
		if (dial())
			break;
	}
	tune();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	s_next = 0;
	if (d >= 0) {
		if (s_digits < 7) {
			s_typed[s_digits++] = (char)('0' + d);
			s_typed[s_digits] = 0;
		}
	} else if (k == KEY_ACT_EXIT) {
		if (!s_digits)
			return APPS_EXIT;
		s_digits = 0;
	} else if (k == KEY_ACT_MENU) {
		uint32_t f = 0;
		if (!s_digits) {
			s_hold = !s_hold;
			return APPS_STAY;
		}
		for (int i = 0; i < 8; i++)
			f = f * 10u + (i < s_digits ? (uint32_t)(s_typed[i] - '0') : 0u);
		s_digits = 0;
		s_f = f;
		s_way = 0;
		s_hold = false;
		s_voice = s_tg = 0;
		if (s_ok) {
			C4FM_Reset(s_room);
			tune();
		}
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		s_hold = true;
		way(k == KEY_ACT_UP ? 1 : -1);
	}
	return APPS_STAY;
}

static void row(uint8_t r)
{
	char b[40], *o = b;
	uint16_t color = COLOR_DIM;

	b[0] = 0;
	if (r == 0) {
		color = COLOR_ACCENT;
		if (s_digits)
			Put(Put(b, s_typed), "_  MENU");
		else if (!s_tried)
			Put(b, "STARTING FM");
		else if (!s_ok)
			Put(b, "FM DID NOT START");
		else if (!s_f)
			Put(b, "TYPE A FREQUENCY");
		else {
			o = PutInt(o, (int)(s_f / 100000u));
			*o++ = '.';
			for (uint32_t k = 1000, f = s_f % 100000u / 10u; k; k /= 10)
				*o++ = (char)('0' + f / k % 10u);
			Put(o, s_hold ? "  HOLD" : "  TRYING");
		}
	} else if (s_ok && s_f) {
		switch (r) {
		case 1:
			o = PutInt(Put(o, "DIAL "), (int)s_dial);
			Put(o, s_f / 100u <= FMRX_MAX_KHZ ? " DIRECT" : s_way & 1u ? " 11TH" : " 9TH");
			break;
		case 2:
			PutInt(Put(o, "LEVEL "), FMRX_Rssi());
			break;
		case 3:
			o = PutInt(Put(o, "SYNC "), (int)gC4fm.syncs);
			o = PutInt(Put(o, " FRAMES "), (int)gC4fm.nids);
			color = gC4fm.nids ? COLOR_RX : COLOR_DIM;
			break;
		case 4:
			o = Put(o, "NAC ");
			for (int i = 8; i >= 0; i -= 4)
				*o++ = "0123456789ABCDEF"[gC4fm.nac >> i & 15u];
			*o = 0;
			break;
		case 5:
			o = PutInt(Put(o, "MSG "), (int)gC4fm.tsbk_ok);
			PutInt(Put(o, " BAD "), (int)gC4fm.tsbk_bad);
			break;
		case 6:
			o = PutInt(Put(o, "VOICE "), (int)s_voice);
			if (s_enc)
				Put(o, " ENCRYPTED");
			break;
		case 7:
			if (s_tg)
				PutInt(Put(o, "GROUP "), (int)s_tg);
			break;
		case 8:
			o = PutInt(Put(o, "ERR% "), (int)(gC4fm.eye * 100.0f));
			PutInt(Put(o, " LOST "), (int)gC4fm.lost);
			break;
		}
	}
	Print(r, b, color);
}

static AppsResult_t tick(bool full)
{
	if (full) {
		Clear("P25 FM", "RX ONLY");
		s_next = 0;
	}
	if (s_row < 10)
		row(s_row++);
	else if (!s_tried) {                                 // the screen says what it is doing first
		s_tried = true;
		start();
		s_row = 0;
	} else if (gAppsUptimeMs >= s_next) {
		s_next = gAppsUptimeMs + 500u;
		s_row = 0;
	}
	if (s_ok) {
		C4FM_Poll();
		if (s_f > FMRX_MAX_KHZ * 100u && !s_hold && gAppsUptimeMs - s_at > TRY_MS) {
			if (gC4fm.nids != s_last)                    // something is here: stay
				s_hold = true;
			else
				way(1);
		}
	}
	return APPS_STAY;
}

USER_APP_RX("P25 FM", enter, key, tick, leave, "0-9  FREQUENCY\nMENU  SET OR HOLD\nUP/DN  OTHER WAYS\nFRAMES P25 HEARD\nEXIT  LEAVE");
