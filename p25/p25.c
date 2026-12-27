// P25: P25 Phase 1 from the receive-audio wire. The BK4819's demodulated audio goes by a wire to the processor's pin 34 (PC6); the
// system reads it 24 000 times a second in an interrupt (WIRE_Start); c4fm.c finds the frames, tsbk.c reads the control channel.
//
// On the radio:  MENU listens on the side's frequency (again: stops)     1 scans the sites in systems.h, or what the sweep found
//                2 sweeps 5 MHz up from the side's frequency             3 follows the strongest control channel found: each call
//                * turns the levels upside down                          EXIT stops, or leaves
// From a PC (the cable, tools/radiomon.py `!app ...`; the radio does nothing else meanwhile):
//   f F       listen on F (10 Hz units)                 x   stop            l SEC  decode that long (up to 40)     s  the totals
//   q F       probe F (1.5 s each way up)
//   n         probe the list once, a line each          w LO HI   sweep LO..HI (12.5 kHz steps, at most 2 MHz; decodes what stands 8 dB over the floor)
//   t F SEC   follow the control channel on F (up to 600 s): @g lines for each call
//   p         voice frames to the PC as they come (@a, 144 bits in hex, as sent), on / off       g  what was found
//   v         the voice on the speaker on / off (on at the start; mbelib, ISC: MBELIB-COPYRIGHT)
#define APP_MODE 1                                       // MODULATION offers it (system 1.0.11)
#define APP_NEEDS "APP_ModeSay"                          // who talks, on the main screen (system 1.0.12)
#include "app/userapp.h"
#include "app/monitor.h"
#include "driver/bk4819.h"
#include "driver/system.h"
#include "c4fm.h"
#include "tsbk.h"
#include "voice.h"
#include "platform/jl_sdk/fmrx.h"
#include "systems.h"

void *malloc(size_t n);
void free(void *p);

#define NHIT    6u
#define NLOG    5u
#define OVER    8                                        // dB over the noise floor: the sweep decodes such a channel
#define SITES   (sizeof SITE / sizeof SITE[0])
#define GROUPS  (sizeof GROUP / sizeof GROUP[0])

typedef struct { uint32_t f; int16_t dbm; uint16_t nac; uint8_t tsbk, ldu; } Hit_t;
typedef struct { uint16_t tg, secs; uint32_t src, f; bool enc; } Call_t;

static void    *s_rx;
static Hit_t    s_hit[NHIT];
static Call_t   s_log[NLOG];
static uint8_t  s_nh, s_nlog, s_mode, s_row;           // mode: 0 still, 1 list, 2 sweep, 3 follow, 4 listen
static uint32_t s_freq, s_now, s_at, s_cc, s_miss, s_next, s_lo;
static uint16_t s_keep2b, s_keep43, s_keep48;
static int16_t  s_dbm, s_floor = -100;                  // s_floor: the quietest channel the sweep has met
static bool     s_on, s_stream, s_inv, s_enc;

// voice: frames queued as they come, made into sound one at a time between the decoder's turns, the sound kept here and handed to the
// system's DAC queue (64 ms) as it empties
#define VQ      48u                                      // voice frames waiting (a P25 voice unit brings nine at once)
#define PCMN    2048u                                    // samples kept, 256 ms
#define LEAD    1360u                                     // 170 ms made before the speaker starts
static uint8_t  (*s_vq)[18];
static int16_t  *s_pcm;
static void     *s_vroom;
static volatile uint32_t s_pin, s_pout;                   // the sound made, and gone on to the DAC (feed(), in the interrupt)
static volatile bool s_feed;
static uint32_t s_vin, s_vout, s_nvoice, s_vus_max, s_vus_sum, s_vlost;
static bool     s_play = true, s_sound, s_hold;
static uint32_t s_got_ms;                                // when the last voice frame came
static uint32_t s_src;
static uint16_t s_tg;

static uint32_t ms(void)                                 // the app's clock stands still while it holds the radio: this one runs
{                                                        // (on past the raw count's own end, after three hours)
	static uint32_t last, rest, total;
	uint32_t now = SYSTEM_Raw(), per = SYSTEM_TicksPerSec() / 1000u;

	if (!per)
		return total;
	rest += now - last;
	last = now;
	total += rest / per;
	rest %= per;
	return total;
}

// ---- what the decoder hands over ----
void C4FM_Tsbk(const uint8_t m[10]) { P25_Tsbk(m, ms()); }
void C4FM_Lc(const uint8_t lc[9])
{
	if (!(lc[0] & 0x3Fu)) {                          // group voice: talkgroup in 4-5, source in 6-8
		s_tg = (uint16_t)(lc[4] << 8 | lc[5]);
		s_src = (uint32_t)lc[6] << 16 | (uint32_t)lc[7] << 8 | lc[8];
	}
}
// These words are read without their Reed-Solomon correction, so one wrong bit looks like an algorithm: the same known one twice in a
// row mutes, and "clear" (0x80) unmutes at once.
static uint8_t  s_alg;
void C4FM_Es(const uint8_t es[12])
{
	uint8_t a = es[9];

	if (a == 0x80u || a == 0)
		s_enc = false;
	else if (a == s_alg && (a == 0x81u || a == 0x83u || a == 0x84u || a == 0x85u || a == 0x9Fu || a == 0xAAu))
		s_enc = true;                                    // DES, 3DES, AES-256, AES-128, DES-XL, ADP
	s_alg = a;
}
void C4FM_Voice(const uint8_t bits[18])
{
	static const char H[] = "0123456789ABCDEF";
	char b[44], *o = b;

	if (s_play && !s_enc && s_vq) {
		if (s_vin - s_vout < VQ) {
			for (unsigned i = 0; i < 18u; i++)
				s_vq[s_vin % VQ][i] = bits[i];
			s_vin++;
			s_got_ms = ms();
		} else
			s_vlost++;
	}
	if (!s_stream)
		return;
	*o++ = '@';
	*o++ = 'a';
	*o++ = ' ';
	for (unsigned i = 0; i < 18u; i++) {
		*o++ = H[bits[i] >> 4];
		*o++ = H[bits[i] & 15u];
	}
	*o = 0;
	MON_Line(b);
}

// ---- the receiver and the wire ----
static const char *num(const char *s, uint32_t *v)
{
	while (*s == ' ')
		s++;
	for (*v = 0; *s >= '0' && *s <= '9'; s++)
		*v = *v * 10u + (uint32_t)(*s - '0');
	return s;
}

static char *fq(char *o, uint32_t f)                     // 85101250 -> "851.01250"
{
	uint32_t r = f % 100000u;
	o = PutInt(o, (int)(f / 100000u));
	*o++ = '.';
	for (uint32_t d = 10000u; d; d /= 10u)
		*o++ = (char)('0' + r / d % 10u);
	*o = 0;
	return o;
}

static void wait_ms(uint32_t ms)
{
	uint32_t t0 = SYSTEM_Raw(), n = (uint32_t)(((uint64_t)SYSTEM_TicksPerSec() * ms) / 1000u);
	while (SYSTEM_Raw() - t0 < n)
		;
}

static int16_t dbm(void) { return (int16_t)((int)(BK4819_ReadRegister(0x67) & 0x1FFu) / 2 - 160); }

// The wire hears the chip's audio output, which lies before the speaker's amplifier. So the amplifier stays off until there is a voice
// (FMRX_PcmStart turns it on, FMRX_PcmStop off): no hiss between the calls. RADIO_ProbeListen turns both on, with 0 both off again.
static void hear(uint32_t f)
{
	RADIO_ProbeListen(f);
	uint16_t af = BK4819_ReadRegister(0x47);
	RADIO_ProbeListen(0);
	BK4819_WriteRegister(0x47, af);
}

static void listen(uint32_t f)                           // squelch open, the receive filters off, the 12.5 kHz filter
{
	if (!s_on) {
		RADIO_ProbeBegin();
		s_keep2b = BK4819_ReadRegister(0x2B);
		s_keep43 = BK4819_ReadRegister(0x43);
		s_keep48 = BK4819_ReadRegister(0x48);
	}
	s_on = true;
	s_freq = s_now = f;
	hear(f);
	BK4819_WriteRegister(0x2B, (uint16_t)(s_keep2b | 0x0700u));
	BK4819_WriteRegister(0x43, 0x4048);
	BK4819_WriteRegister(0x48, 0xB3B0);                  // the chip's own sound down (its DAC gain 0): the raw signal hardly heard,
}                                                        // the decoded voice (the processor's DAC) over it; the wire still decodes

// LISTENING decodes without a break: the wire and the decoder run on between the app's turns, and the screen is drawn a row
// at a time beside them. (1.4 decoded a second, stopped, drew and began again, and lost the frames in between.)
static bool     s_cont;

static void cont_stop(void)
{
	if (!s_cont)
		return;
	WIRE_Stop();
	s_cont = false;
}

static void quiet(void)
{
	cont_stop();
	if (!s_on)
		return;
	BK4819_WriteRegister(0x2B, s_keep2b);
	BK4819_WriteRegister(0x43, s_keep43);
	BK4819_WriteRegister(0x48, s_keep48);
	RADIO_ProbeEnd();
	s_on = false;
}

static void feed(void);

static void tap(const int16_t *x, uint32_t n)            // in the wire's interrupt (driver/wire.h): into the decoder's ring
{
	int16_t b[WIRE_BLOCK];

	if (!s_inv) {
		C4FM_Feed24(x, n);
	} else {
		for (uint32_t i = 0; i < n && i < WIRE_BLOCK; i++)
			b[i] = (int16_t)-x[i];
		C4FM_Feed24(b, n);
	}
	if (s_feed)
		feed();
}

// The sound on to the system's DAC queue, in the wire's interrupt: that queue is 64 ms, and a turn of the main loop is longer in a
// busy call (the speaker ran dry and frames were dropped: one NRF radio, 2026-12-26). play() says when.
static void feed(void)
{
	while (s_pout != s_pin) {
		uint32_t k = s_pin - s_pout, at = s_pout % PCMN, n;
		if (k > PCMN - at)
			k = PCMN - at;
		n = FMRX_PcmPut(s_pcm + at, k);
		s_pout += n;
		if (n < k)
			break;
	}
}

// The sound on to the DAC, with a head start: frames come in bunches (nine every 180 ms), so without some in hand
// the speaker runs dry before each bunch and the voice is chopped. LEAD samples are made first, and again whenever it ran dry.
static void play(void)
{
	uint32_t have = s_pin - s_pout;

	if (!s_sound || (!have && FMRX_PcmQueued() == 0u))
		s_hold = true, s_feed = false;
	if (s_hold) {
		if (!have || (have < LEAD && (s_vout != s_vin || ms() - s_got_ms < 250u)))
			return;                                      // more of the call is still to come
		if (!s_sound)
			s_sound = FMRX_PcmStart();
		if (!s_sound)
			return;
		s_hold = false;
	}
	s_feed = WIRE_On();
	if (!s_feed)                                         // no interrupt to do it
		feed();
}

// Voice frames into sound while there is room: up to three a turn, eight once more than six wait (in a busy call a turn takes
// 60 ms and more; one a turn was too few once it took longer than a frame's 20 ms). The sound then on to the DAC.
static void sound(void)
{
	for (unsigned done = 0; done < (s_vin - s_vout > 6u ? 8u : 3u) && s_vout != s_vin && s_vroom && s_pcm && PCMN - (s_pin - s_pout) >= 160u; done++) {
		int16_t out[160];
		uint32_t t = SYSTEM_Raw(), us;

		VOICE_Frame(s_vq[s_vout++ % VQ], out);
		us = (uint32_t)(((uint64_t)(SYSTEM_Raw() - t) * 1000000u) / SYSTEM_TicksPerSec());
		s_vus_sum += us;
		if (us > s_vus_max)
			s_vus_max = us;
		s_nvoice++;
		for (unsigned i = 0; i < 160u; i++)
			s_pcm[(s_pin + i) % PCMN] = out[i];
		s_pin += 160u;
		C4FM_Poll();                                     // the signal read between: a frame takes 9 ms
	}
	play();
}

static void sound_end(void)                              // the call is over: the amplifier off once what was made has played
{
	if (s_sound && s_vout == s_vin && s_pout == s_pin && ms() - s_got_ms > 500u && FMRX_PcmQueued() == 0u) {
		s_feed = false, FMRX_PcmStop();
		s_sound = false;
	}
}

static void decode_ms(uint32_t len)                      // the wire's samples through the decoder for ms; the radio waits meanwhile
{
	uint32_t t0 = ms();

	cont_stop();
	C4FM_Reset(s_rx);
	if (!WIRE_Start(tap)) {
		s_miss = 0xFFFFFFFFu;
		return;
	}
	while (ms() - t0 < len) {
		C4FM_Poll();
		sound();
		SYSTEM_WatchdogClear();
	}
	WIRE_Stop();
	C4FM_Poll();
	s_miss = WIRE_Filled() + gC4fm.lost;
	sound_end();
}

static bool cont_go(uint32_t f)                          // decoding on f from here on, the wire running on over a retune
{
	if (s_cont && s_freq == f)
		return true;
	listen(f);
	C4FM_Reset(s_rx);
	if (!s_cont) {
		if (!WIRE_Start(tap)) {
			s_miss = 0xFFFFFFFFu;
			return false;
		}
		s_cont = true;
	}
	return true;
}

static void cont_turn(void)                              // what came since the last turn
{
	C4FM_Poll();
	sound();
	sound_end();
	s_miss = WIRE_Filled() + gC4fm.lost;
}

static void cont_run(void)                               // LISTENING, every turn of the app
{
	if (cont_go(gVfo.freq))
		cont_turn();
}

// ---- finding P25 ----
static bool p25_seen(void) { return gC4fm.tsbk_ok >= 2u || gC4fm.ldus >= 2u; }

static void keep_hit(uint32_t f)
{
	unsigned i;
	for (i = 0; i < s_nh && s_hit[i].f != f; i++)
		;
	if (i == s_nh) {
		if (s_nh < NHIT)
			s_nh++;
		else
			for (i = 0; i + 1u < NHIT; i++)
				s_hit[i] = s_hit[i + 1u];
		i = s_nh - 1u;
	}
	s_hit[i].f = f;
	s_hit[i].dbm = s_dbm;
	s_hit[i].nac = gC4fm.nac;
	s_hit[i].tsbk = (uint8_t)(gC4fm.tsbk_ok > 255u ? 255u : gC4fm.tsbk_ok);
	s_hit[i].ldu = (uint8_t)(gC4fm.ldus > 255u ? 255u : gC4fm.ldus);
}

static bool probe(uint32_t f, bool say)                  // 1.5 s each way up
{
	char b[100], *o;
	bool inv0 = s_inv, got = false;

	listen(f);
	wait_ms(60);
	s_dbm = dbm();
	for (unsigned t = 0; t < 2u && !got; t++) {
		s_inv = t ? !inv0 : inv0;
		decode_ms(1500);
		got = p25_seen();
		if (say) {
			o = fq(Put(b, "@n "), f);
			o = PutInt(Put(o, " dbm "), s_dbm);
			o = PutInt(Put(o, " syncs "), (int)gC4fm.syncs);
			o = PutInt(Put(o, " tsbk "), (int)gC4fm.tsbk_ok);
			o = PutInt(Put(o, " ldu "), (int)gC4fm.ldus);
			o = PutInt(Put(o, " nac "), gC4fm.nac);
			o = PutInt(Put(o, " inv "), s_inv);
			Put(o, got ? " P25" : "");
			MON_Line(b);
		}
	}
	if (got)
		keep_hit(f);
	else
		s_inv = inv0;
	return got;
}

static uint32_t sweep(uint32_t lo, uint32_t hi, uint32_t most, bool say)   // returns where it stopped
{
	char b[50], *o;
	uint32_t f = lo, n = 0;
	int16_t low = 0;

	for (uint32_t g = lo; g <= hi && g < lo + 32u * 1250u; g += 1250u) {   // the floor: the quietest of the first 32
		listen(g);
		wait_ms(25);
		if (dbm() < low)
			low = dbm();
		SYSTEM_WatchdogClear();
	}
	s_floor = low;
	for (; f <= hi && n < most; f += 1250u, n++) {
		listen(f);
		wait_ms(25);
		s_dbm = dbm();
		SYSTEM_WatchdogClear();
		if (s_dbm < s_floor)
			s_floor = s_dbm;
		if (s_dbm < s_floor + OVER)
			continue;
		if (say) {
			o = fq(Put(b, "@w "), f);
			PutInt(Put(o, " dbm "), s_dbm);
			MON_Line(b);
		}
		probe(f, say);
	}
	return f;
}

// ---- following a control channel ----
static const char *group(uint16_t tg)
{
	for (unsigned i = 0; i < GROUPS; i++)
		if (GROUP[i].tg && GROUP[i].tg == tg)
			return GROUP[i].name;
	return 0;
}

static void say_call(const char *what, const Call_t *c)
{
	char b[100], *o;

	o = PutInt(Put(Put(b, what), " tg "), c->tg);
	o = PutInt(Put(o, " src "), (int)c->src);
	o = fq(Put(o, " f "), c->f);
	o = PutInt(Put(o, " secs "), c->secs);
	Put(o, c->enc ? " encrypted" : "");
	MON_Line(b);
}

// Every turn of the app, decoding without a break. (Until 1.5 it decoded a second, stopped, and began again: at each second a part of the
// call was lost, and the call's start before the second on the control channel was over.)
#define CALL_WAIT 1500u                                  // ms on a voice channel without any voice before going back,
#define CALL_OVER 1000u                                  // and after its last voice
static Call_t   s_c;                                     // the call it is on
static bool     s_oncall;
static uint32_t s_call_t, s_heard, s_ldus, s_last_end, s_seen;   // s_seen: grants before this are over
static uint16_t s_last_tg;

static void follow_start(void)
{
	cont_stop();
	s_oncall = false;
	s_last_tg = 0;
	s_seen = ms();
}

static void follow_turn(bool say)
{
	uint32_t now;

	if (!cont_go(s_oncall ? s_c.f : s_cc))
		return;
	cont_turn();
	now = ms();
	if (!s_oncall) {                                     // the control channel: the newest call with a frequency, at once
		for (unsigned i = 0; i < P25_CALLS; i++) {
			const P25Call_t *g = &gP25.call[i];
			if (!g->tg || (int32_t)(g->at - s_seen) < 0 || !g->freq || g->freq == s_cc)
				continue;
			if (g->tg == s_last_tg && now - s_last_end < 2000u)   // just left it: give the next one a chance
				continue;
			s_c = (Call_t){ g->tg, 0, g->src, g->freq, (g->opts & 0x40u) != 0 };
			if (say)
				say_call("@g grant", &s_c);
			s_tg = 0;
			s_src = 0;
			s_enc = false;
			s_alg = 0;
			s_ldus = 0;
			s_call_t = s_heard = now;
			s_oncall = true;
			return;
		}
		return;
	}
	if (gC4fm.ldus != s_ldus) {
		s_ldus = gC4fm.ldus;
		s_heard = now;
	}
	if (s_tg) {
		s_c.tg = s_tg;
		s_c.src = s_src ? s_src : s_c.src;
	}
	s_c.enc |= s_enc;
	s_c.secs = (uint16_t)((s_heard - s_call_t + 999u) / 1000u);
	if (now - s_heard < (s_ldus ? CALL_OVER : CALL_WAIT))
		return;
	for (unsigned i = NLOG - 1u; i; i--)
		s_log[i] = s_log[i - 1u];
	s_log[0] = s_c;
	if (s_nlog < NLOG)
		s_nlog++;
	if (say)
		say_call("@g end", &s_c);
	s_last_tg = s_c.tg;
	s_last_end = s_seen = now;
	s_oncall = false;
}

// ---- the PC ----
static void totals(void)
{
	char b[320], *o;                                     // 22 words and numbers: counts that run on pass 150 characters

	o = PutInt(Put(b, "@s syncs "), (int)gC4fm.syncs);
	o = PutInt(Put(o, " nids "), (int)gC4fm.nids);
	o = PutInt(Put(o, " bad "), (int)gC4fm.nid_bad);
	o = PutInt(Put(o, " tsbk "), (int)gC4fm.tsbk_ok);
	o = PutInt(Put(o, " bad "), (int)gC4fm.tsbk_bad);
	o = PutInt(Put(o, " ldu "), (int)gC4fm.ldus);
	o = PutInt(Put(o, " nac "), gC4fm.nac);
	o = PutInt(Put(o, " missed "), (int)s_miss);
	o = PutInt(Put(o, " wacn "), (int)gP25.wacn);
	o = PutInt(Put(o, " sys "), gP25.sys);
	o = PutInt(Put(o, " site "), gP25.site);
	o = PutInt(Put(o, " bands "), gP25.bands);
	o = PutInt(Put(o, " grants "), (int)gP25.grants);
	o = PutInt(Put(o, " tg "), s_tg);
	o = PutInt(Put(o, " src "), (int)s_src);
	o = PutInt(Put(o, " inv "), s_inv);
	o = PutInt(Put(o, " voice "), (int)s_nvoice);
	o = PutInt(Put(o, " us "), s_nvoice ? (int)(s_vus_sum / s_nvoice) : 0);
	o = PutInt(Put(o, " max "), (int)s_vus_max);
	PutInt(Put(o, " vlost "), (int)s_vlost);
	MON_Line(b);
}

static bool command(const char *s0)
{
	char b[80], *o;
	uint32_t v, w;

	if (!s_rx)
		return false;
	switch (*s0) {
	case 'f':
		num(s0 + 1, &v);
		if (v < 1800000u || v > 130000000u)
			return false;
		listen(v);
		fq(Put(b, "@f "), v);
		MON_Line(b);
		return true;
	case 'x':
		quiet();
		MON_Line("@x");
		return true;
	case 'i':
		s_inv = !s_inv;
		totals();
		return true;
	case 'l':
		num(s0 + 1, &v);
		if (v < 1u || v > 40u || !s_on)
			return false;
		decode_ms(v * 1000u);
		totals();
		return true;
	case 's':
		totals();
		return true;
	case 'q':
		num(s0 + 1, &v);
		if (v < 1800000u || v > 130000000u)
			return false;
		probe(v, true);
		quiet();
		MON_Line("@q done");
		return true;
	case 'n':
		for (unsigned i = 0; i < SITES; i++)
			for (unsigned j = 0; j < 4u; j++)
				if (SITE[i].cc[j])
					probe(SITE[i].cc[j], true);
		quiet();
		MON_Line("@n done");
		return true;
	case 'w':
		num(num(s0 + 1, &v), &w);
		if (v < 1800000u || w > 130000000u || w < v || w - v > 200000u)
			return false;
		sweep(v, w, 0xFFFFFFFFu, true);
		quiet();
		MON_Line("@w done");
		return true;
	case 't': {
		uint32_t t0 = ms();
		num(num(s0 + 1, &v), &w);
		if (v < 1800000u || v > 130000000u || w < 1u || w > 600u)
			return false;
		s_cc = v;
		follow_start();
		while (ms() - t0 < w * 1000u) {
			follow_turn(true);
			SYSTEM_WatchdogClear();
		}
		quiet();
		MON_Line("@t done");
		return true;
	}
	case 'v':
		s_play = !s_play;
		MON_Line(s_play ? "@v voice on" : "@v voice off");
		return true;
	case 'p':
		s_stream = !s_stream;
		MON_Line(s_stream ? "@p on" : "@p off");
		return true;
	case 'g':
		for (unsigned i = 0; i < s_nh; i++) {
			o = fq(Put(b, "@h "), s_hit[i].f);
			o = PutInt(Put(o, " dbm "), s_hit[i].dbm);
			o = PutInt(Put(o, " nac "), s_hit[i].nac);
			o = PutInt(Put(o, " tsbk "), s_hit[i].tsbk);
			PutInt(Put(o, " ldu "), s_hit[i].ldu);
			MON_Line(b);
		}
		for (unsigned i = 0; i < s_nlog; i++)
			say_call("@l", &s_log[i]);
		MON_Line("@g done");
		return true;
	}
	return false;
}

// ---- on the radio ----
// ---- as a mode of the main screen (MODULATION: this app's name) ----
// The system enters the app with gAppMode set (the main screen's frequency, already tuned) and leaves it at once; it then goes on
// here in the background: the wire's samples through the decoder, the voice on the speaker. Ended (tick(false)) when another app
// opens or the side, its mode or frequency changes; the radio's own settings back with RADIO_Apply.
static bool     s_vmode;
static uint32_t s_vm_ms, s_vm_flip, s_vm_syncs, s_vm_said;

static void vm_who(void)                                 // who talks, on the main screen once a call (as other radios show it)
{
	uint32_t now = (uint32_t)s_tg << 16 ^ s_src ^ (s_enc ? 0x80000000u : 0u);
	char b[24], *o;

	if (!s_tg || now == s_vm_said)
		return;
	s_vm_said = now;
	o = PutInt(Put(b, "TG "), s_tg);
	if (s_enc)
		Put(o, " ENCRYPTED");
	else if (s_src)
		PutInt(Put(o, " FROM "), (int)s_src);
	APP_ModeSay(b, s_enc ? COLOR_WARN : COLOR_INFO);
}

static void vm_regs(void)                                // the receive filters off, 12.5 kHz, the chip's own sound down; again after the radio
{
	uint16_t r = BK4819_ReadRegister(0x2B);

	if ((r & 0x0700u) != 0x0700u)
		BK4819_WriteRegister(0x2B, (uint16_t)(r | 0x0700u));
	if (BK4819_ReadRegister(0x43) != 0x4048u)
		BK4819_WriteRegister(0x43, 0x4048);
	r = BK4819_ReadRegister(0x48);
	if (r & 0xFu)
		BK4819_WriteRegister(0x48, (uint16_t)(r & ~0xFu));
}

// The wire hears what the chip's audio output gives, and the squelch mutes that: a digital signal sounds like noise to it, so it closed
// in the middle of a call, and the tail cut did on every fade. The output stays open (REG_47 bits 8-11: 1, FM); the speaker's
// amplifier is still the squelch's and the voice's.
static void vm_open(void)
{
	uint16_t r = BK4819_ReadRegister(0x47);

	if ((r & 0x0F00u) != 0x0100u)
		BK4819_WriteRegister(0x47, (uint16_t)((r & ~0x0F00u) | 0x0100u));
}

static void vm_free(void)
{
	WIRE_Stop();
	C4FM_Reset(0);
	if (s_sound)
		s_feed = false, FMRX_PcmStop();
	s_sound = false;
	VOICE_Reset(0);
	s_feed = false;
	free(s_pcm);
	free(s_vq);
	free(s_vroom);
	free(s_rx);
	s_pcm = 0;
	s_vq = 0;
	s_vroom = 0;
	s_rx = 0;
}

static void vm_end(void)
{
	if (!s_vmode)
		return;
	vm_free();
	RADIO_Apply();
	s_vmode = false;
}

static void vm_tick(bool run)
{
	uint32_t now;

	if (!run) {
		vm_end();
		return;
	}
	vm_open();
	C4FM_Poll();
	sound();
	vm_who();
	now = ms();
	if (now - s_vm_ms >= 250u) {
		s_vm_ms = now;
		vm_regs();
		sound_end();
	}
	if (now - s_vm_flip >= 2000u) {                      // no frame sync in 2 s: the levels the other way up
		s_vm_flip = now;
		if (gC4fm.syncs == s_vm_syncs && s_vout == s_vin) {
			s_inv = !s_inv;
			s_tg = 0;                                    // the call is over: the next one is said again
			s_src = 0;
			s_enc = false;
			s_vm_said = 0;
		}
		s_vm_syncs = gC4fm.syncs;
	}
}

static void vm_start(void)
{
	s_rx = malloc(C4FM_ROOM);
	s_vroom = malloc(VOICE_ROOM);
	s_vq = malloc(VQ * 18u);
	s_pcm = malloc(PCMN * 2u);
	s_feed = false;
	s_vin = s_vout = s_pin = s_pout = 0;
	s_sound = false;
	s_play = true;
	if (!s_rx || !s_vroom || !s_vq || !s_pcm) {
		vm_free();
		return;
	}
	C4FM_Reset(s_rx);
	VOICE_Reset(s_vroom);
	vm_regs();
	vm_open();
	if (!WIRE_Start(tap)) {
		vm_free();
		RADIO_Apply();
		return;
	}
	s_vm_ms = s_vm_flip = ms();
	s_vm_syncs = 0;
	s_vmode = true;
}

static void enter(void)
{
	if (gAppMode) {                                       // as the main screen's mode
		vm_start();
		return;
	}
	APP_HoldSaves(true);
	APP_OwnSide();
	s_rx = malloc(C4FM_ROOM);
	C4FM_Reset(s_rx);
	s_vroom = malloc(VOICE_ROOM);
	s_vq = malloc(VQ * 18u);
	s_pcm = malloc(PCMN * 2u);
	VOICE_Reset(s_vroom);
	s_feed = false;
	s_vin = s_vout = s_pin = s_pout = 0;
	s_nvoice = s_vus_max = s_vus_sum = s_vlost = 0;
	s_sound = false;
	P25_Reset();
	s_on = false;
	s_mode = 0;
	gMonApp = command;
}

static void leave(void)
{
	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	gMonApp = 0;
	quiet();
	C4FM_Reset(0);
	if (s_sound)
		s_feed = false, FMRX_PcmStop();
	s_sound = false;
	VOICE_Reset(0);
	s_feed = false;
	free(s_pcm);
	free(s_vq);
	free(s_vroom);
	s_pcm = 0;
	s_vq = 0;
	s_vroom = 0;
	free(s_rx);
	s_rx = 0;
	APP_HoldSaves(false);
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) {
		if (!s_mode)
			return APPS_EXIT;
		s_mode = 0;
		quiet();
		return APPS_STAY;
	}
	if (!s_rx)
		return APPS_STAY;
	if ((k == KEY_UP || k == KEY_DOWN) && (s_mode == 0u || s_mode == 4u)) {   // tune: the next channel or step; listening goes on there
		APP_Step(k == KEY_UP ? 1 : -1);
		P25_Reset();
		return APPS_STAY;
	}
	if (k == KEY_ACT_MENU) {
		s_mode = s_mode == 4u ? 0u : 4u;
		if (!s_mode)
			quiet();
		P25_Reset();
	} else if (k == KEY_1) {
		s_mode = 1;
		s_at = 0;
	} else if (k == KEY_2) {
		s_mode = 2;
		s_lo = gVfo.freq;
		s_at = s_lo;
	} else if (k == KEY_3) {
		unsigned b = 0;
		for (unsigned i = 1; i < s_nh; i++)
			if (s_hit[i].dbm > s_hit[b].dbm && s_hit[i].tsbk)
				b = i;
		s_cc = s_nh ? s_hit[b].f : gVfo.freq;
		P25_Reset();
		follow_start();
		s_mode = 3;
	} else if (k == KEY_STAR) {
		s_inv = !s_inv;
	}
	return APPS_STAY;
}

static void step(void)                                   // one piece of the work, between two pictures
{
	switch (s_mode) {
	case 1: {
		uint32_t n = 0, f = 0;                           // the sites' control channels, or else what was found
		for (unsigned i = 0; i < SITES && !f; i++)
			for (unsigned j = 0; j < 4u && !f; j++)
				if (SITE[i].cc[j] && n++ == s_at % 24u)
					f = SITE[i].cc[j];
		if (!n) {
			if (!s_nh) {
				s_mode = 2;                              // nothing to scan: sweep first
				s_lo = s_at = gVfo.freq;
				return;
			}
			f = s_hit[s_at % s_nh].f;
		} else if (!f) {
			s_at = 0;
			return;
		}
		probe(f, false);
		s_at++;
		return;
	}
	case 2:
		if (s_at < s_lo || s_at > s_lo + 500000u)
			s_at = s_lo;
		s_at = sweep(s_at, s_lo + 500000u, 24u, false);
		if (s_at > s_lo + 500000u)
			s_at = s_lo;
		return;
	}
}

static AppsResult_t tick(bool full)
{
	char b[40], *o = b;

	if (full) {
		Clear("P25", "RX ONLY");
		s_row = 0;
	}
	if (s_mode == 4u && s_rx)
		cont_run();
	else if (s_mode == 3u && s_rx)
		follow_turn(false);
	if (s_row >= 10u) {
		if ((s_mode == 1u || s_mode == 2u) && s_rx) {
			step();
			s_row = 0;
			return APPS_STAY;
		}
		if (gAppsUptimeMs < s_next)
			return APPS_STAY;
		s_next = gAppsUptimeMs + 500u;
		s_row = 0;
		if (s_mode >= 3u)
			s_dbm = dbm();
	}
	b[0] = 0;
	switch (s_row) {
	case 0:
		Put(b, !s_rx ? "NO ROOM" : s_mode == 1u ? "SCAN" : s_mode == 2u ? "SWEEP 5 MHZ" : s_mode == 3u ? "FOLLOWING" :
		       s_mode == 4u ? "LISTENING" : "MENU 1 2 3: SEE HELP");
		break;
	case 1:
		if (s_mode)
			Put(PutInt(Put(fq(b, s_now), " "), s_dbm), " DBM");
		break;
	case 2:
		if (s_mode == 3u || s_mode == 4u) {
			o = PutInt(Put(b, "NAC "), gC4fm.nac);
			PutInt(Put(o, " SITE "), gP25.site);
		} else {
			PutInt(Put(b, "P25 FOUND ON "), s_nh);
		}
		break;
	case 3:
		if (s_mode == 3u || s_mode == 4u)
			PutInt(Put(PutInt(Put(b, "MSGS "), (int)gP25.msgs), " CALLS "), (int)gP25.grants);
		break;
	case 9:
		Put(b, s_inv ? "* LEVELS: FLIPPED" : "* LEVELS: NORMAL");
		break;
	default:
		if (s_mode == 3u || s_mode == 4u) {
			unsigned i = s_row - 4u;
			if (s_mode == 4u && i == 0u && s_tg) {
				const char *n = group(s_tg);
				o = n ? Put(b, n) : PutInt(Put(b, "TG "), s_tg);
				Put(o, s_enc ? " ENC" : "");
			} else if (s_mode == 3u && i < s_nlog) {
				const Call_t *c = &s_log[i];
				const char *n = group(c->tg);
				o = n ? Put(b, n) : PutInt(b, c->tg);
				o = PutInt(Put(o, " "), c->secs);
				Put(o, c->enc ? "S ENC" : "S");
			}
		} else if (s_row - 4u < s_nh) {
			const Hit_t *h = &s_hit[s_row - 4u];
			PutInt(Put(PutInt(Put(fq(b, h->f), " "), h->dbm), " N"), h->nac);
		}
	}
	Print(s_row, b, s_row < 4u ? COLOR_TEXT : COLOR_DIM);
	s_row++;
	return APPS_STAY;
}

USER_APP_RX("P25", enter, key, tick, leave,
            "MENU  LISTEN HERE\nUP/DN  TUNE\n1  SCAN AND SITES\n2  SWEEP 5 MHZ UP\n3  FOLLOW CALLS\n*  FLIP LEVELS\nEXIT  STOP/LEAVE\nNEEDS THE RX WIRE");
