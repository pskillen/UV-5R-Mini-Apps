// DMR: both time slots, read from the receive-audio wire (PC6, pin 34; the system's sampler, WIRE_Start) and decoded here: the
// colour code, who talks to which talkgroup in each slot (and the name they send), text messages, and the voice (AMBE+2, by
// mbelib, ISC: MBELIB-COPYRIGHT) on the speaker. It follows the calls of trunked systems: Tier III, and Motorola's Capacity
// Plus and Connect Plus. Receive only; encrypted calls and data are marked and stay unread. The facts of ETSI TS 102 361 as
// MMDVMHost's and DSD's sources describe it; nothing of their GPL code is here.
// On the radio: MENU listens on the side's frequency until MENU again; UP / DOWN tune (the next channel or step, as on the main
// screen); 1 scans the memory channels, staying where someone talks; 2 picks the slot to hear (either, 1, 2); 3 follows a
// trunked system from this frequency (its control or rest channel); 4 the text messages (UP / DOWN: older, newer).
// Following: a system names a channel by a number. Which frequency that is, the app finds by listening for the call on the
// memory channels (so put the site's frequencies there), and remembers while it is open; a Tier III grant may also say it.
// From the PC (radiomon `!app ...`; the radio does nothing else meanwhile):
//   f F       listen on F (10 Hz units)                 x   stop            l SEC  decode that long (up to 40)     s  the totals
// The screen says how long ago the last call in each slot was, and how the last voice came in: GOOD, FAIR or WEAK, and how many percent
// of its protected bits were wrong.
//   m         the text messages                         o   the voice on the speaker on / off (on at the start)
//   p         voice frames to the PC as they come (@a slot, 72 bits in hex), on / off; never those of an encrypted call
#define APP_VERSION "1.6"
#define APP_MODE 1                                       // MODULATION offers it (system 1.0.11)
#define APP_NEEDS "APP_ModeSay"                          // who talks, on the main screen (system 1.0.12)
#include "app/userapp.h"
#include "app/monitor.h"
#include "driver/bk4819.h"
#include "driver/system.h"
#include "platform/jl_sdk/fmrx.h"
#include "store/channels.h"
#include "dmr.h"
#include "avoice.h"

void *malloc(size_t n);
void free(void *p);

// voice: frames queued as they come, made into sound one at a time between the decoder's turns, the sound kept here and handed
// to the system's DAC queue (64 ms) as it empties
#define VQ      48u                                      // almost a second
#define PCMN    2048u                                    // samples kept, 256 ms
#define LEAD    1360u                                     // 170 ms made before the speaker starts
#define LINE    (-112)                                   // dBm: the scan waits to decode only on channels over this
#define NONE    2u
#define NLOG    4u                                       // text messages kept
#define NMAP    16u                                      // trunked channels whose frequency is known

enum { HOME, HUNT, CALL };                               // following: on the control channel, looking for a call, on it
typedef struct { uint16_t ch; uint32_t f; } Chan_t;

static void    *s_rx, *s_vroom;
static uint8_t (*s_vq)[AVOICE_BITS];
static int16_t  *s_pcm;
static volatile uint32_t s_pin, s_pout;                   // the sound made, and gone on to the DAC (feed(), in the interrupt)
static volatile bool s_feed;
static uint32_t s_vin, s_vout, s_nvoice, s_vus_max, s_vus_sum, s_vlost;
static bool     s_play = true, s_sound, s_hold, s_stream;
static uint8_t  s_want;                                  // the slot to hear: 0 either, 1, 2
static uint8_t  s_cur = NONE;                            // the decoder's track now heard
static uint32_t s_cur_ms, s_got_ms;                      // the last frame of the slot heard; of any it queued

static uint16_t s_keep2b, s_keep43, s_keep48;
static bool     s_on, s_run, s_scan, s_vmode;
static uint32_t s_freq, s_next, s_since, s_talk;
static int      s_chan;
static uint8_t  s_row;
static DmrMsg_t *s_log;                                  // the newest first
static uint32_t s_nlog, s_msgs;                          // messages ever; the decoder's count already taken
static uint8_t  s_page, s_back;                          // 1: the messages; how far back
static bool     s_follow, s_used_map, s_got;             // s_got: the followed call has been heard
static uint8_t  s_state, s_wslot, s_sys, s_rest;
static uint16_t s_ch;                                    // the channel number hunted or on
static uint32_t s_dst, s_homef, s_t, s_hunt_t, s_heard, s_sync_ms, s_syncs, s_grants, s_caps, s_skip, s_skip_ms, s_followed;
static int      s_first;
static Chan_t   s_map[NMAP];
static uint8_t  s_nmap, s_mapi;

static uint32_t ms(void)                                 // the app's clock stands still while it holds the radio: this one runs
{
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

static bool same(uint32_t dst)                           // Capacity Plus names its talkgroups by their low byte
{
	return s_sys == DMR_CAPPLUS ? (dst & 255u) == (s_dst & 255u) : dst == s_dst;
}

// ---- what the decoder hands over ----
void DMR_Voice(unsigned t, const uint8_t *bits)
{
	const DmrSlot_t *o = &gDmr.t[t];

	if (!s_play || !s_vq || o->enc)
		return;
	if (s_follow && s_state != HOME) {                   // on a followed call: only it
		if (!o->known || !same(o->dst) || (s_wslot && o->slot && o->slot != s_wslot))
			return;
	} else if (!s_follow && s_want && o->slot && o->slot != s_want)
		return;
	if (s_cur != t) {                                    // one slot at a time: the other waits until this one is over
		if (s_cur != NONE && gDmr.t[s_cur].voice && !gDmr.t[s_cur].enc && ms() - s_cur_ms < 300u)
			return;
		s_cur = (uint8_t)t;
		AVOICE_Reset(s_vroom);
	}
	s_cur_ms = ms();
	if (s_stream) {
		static const char H[] = "0123456789ABCDEF";
		char b[56], *q = PutInt(Put(b, "@a "), o->slot);
		*q++ = ' ';
		for (unsigned i = 0; i < AVOICE_BITS; i++) {
			*q++ = H[bits[i] >> 4];
			*q++ = H[bits[i] & 15u];
		}
		*q = 0;
		MON_Line(b);
	}
	if (s_vin - s_vout < VQ) {
		for (unsigned i = 0; i < AVOICE_BITS; i++)
			s_vq[s_vin % VQ][i] = bits[i];
		s_vin++;
		s_got_ms = s_cur_ms;
	} else {
		s_vlost++;
		if (s_stream) {                                  // why the sound does not empty it
			char b[80], *q = PutInt(Put(b, "@l pcm "), (int)(s_pin - s_pout));
			q = PutInt(Put(q, " dac "), (int)FMRX_PcmQueued());
			q = PutInt(Put(q, " sound "), s_sound);
			PutInt(Put(q, " hold "), s_hold);
			MON_Line(b);
		}
	}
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

// The sound on to the DAC, with a head start: frames come in bunches (three every 60 ms), so without some in hand
// the speaker runs dry before each bunch and the voice is chopped. LEAD samples are made first, and again whenever it ran dry.
static void play(void)
{
	uint32_t have = s_pin - s_pout;

	if (!s_sound || (!have && FMRX_PcmQueued() == 0u))
		s_hold = true, s_feed = false;
	if (s_hold) {
		if (!have || (have < LEAD && (s_vout != s_vin || ms() - s_got_ms < 150u)))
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

		AVOICE_Frame(s_vq[s_vout++ % VQ], out);
		us = (uint32_t)(((uint64_t)(SYSTEM_Raw() - t) * 1000000u) / SYSTEM_TicksPerSec());
		s_vus_sum += us;
		if (us > s_vus_max)
			s_vus_max = us;
		s_nvoice++;
		for (unsigned i = 0; i < 160u; i++)
			s_pcm[(s_pin + i) % PCMN] = out[i];
		s_pin += 160u;
		DMR_Poll();                                      // the signal read between: a frame takes 10 ms
	}
	play();
}

static void sound_end(void)                              // the amplifier off once what was made has played, and nothing new came
{
	if (s_sound && s_vout == s_vin && s_pout == s_pin && FMRX_PcmQueued() == 0u && ms() - s_cur_ms > 300u) {
		s_feed = false, FMRX_PcmStop();
		s_sound = false;
	}
}

static void tap(const int16_t *x, uint32_t n)            // in the wire's interrupt
{
	DMR_Push(x, n);
	if (s_feed)
		feed();
}

static bool buffers(void)
{
	s_rx = malloc(DMR_ROOM);
	s_vroom = malloc(AVOICE_ROOM);
	s_vq = malloc(VQ * AVOICE_BITS);
	s_pcm = malloc(PCMN * 2u);
	s_feed = false;
	s_vin = s_vout = s_pin = s_pout = 0;
	s_nvoice = s_vus_max = s_vus_sum = s_vlost = 0;
	s_sound = false;
	s_cur = NONE;
	s_msgs = s_nlog = s_grants = s_caps = 0;
	s_log = malloc(NLOG * sizeof *s_log);
	if (!s_rx || !s_vroom || !s_vq || !s_pcm || !s_log)
		return false;
	DMR_Reset(s_rx);
	AVOICE_Reset(s_vroom);
	return true;
}

static void buffers_free(void)
{
	DMR_Reset(0);
	if (s_sound)
		s_feed = false, FMRX_PcmStop();
	s_sound = false;
	AVOICE_Reset(0);
	s_feed = false;
	free(s_pcm);
	free(s_vq);
	free(s_vroom);
	free(s_rx);
	free(s_log);
	s_log = 0;
	s_pcm = 0;
	s_vq = 0;
	s_vroom = 0;
	s_rx = 0;
}

static void harvest(void)                                // the decoder's new text messages into the app's list
{
	uint32_t n = gDmr.msgs - s_msgs;

	if (!n || !s_log)
		return;
	for (uint32_t i = n > NLOG ? NLOG : n; i-- > 0u;) {
		const DmrMsg_t *m = DMR_Msg(i);
		if (!m)
			continue;
		for (unsigned k = NLOG - 1u; k; k--)
			s_log[k] = s_log[k - 1u];
		s_log[0] = *m;
		s_nlog++;
	}
	s_msgs = gDmr.msgs;
}

static void fresh(void)                                  // another frequency: nothing of the last one
{
	harvest();
	s_msgs = s_grants = s_caps = s_syncs = 0;
	DMR_Reset(s_rx);
	s_vin = s_vout;
	s_feed = false;
	s_pin = s_pout;
	s_cur = NONE;
}

// ---- the receiver, held by the app ----
// The wire hears the chip's audio output, which lies before the speaker's amplifier. So the amplifier stays off until there is a voice
// (FMRX_PcmStart turns it on, FMRX_PcmStop off): no hiss between the calls. RADIO_ProbeListen turns both on, with 0 both off again.
static void hear(uint32_t f)
{
	RADIO_ProbeListen(f);
	uint16_t af = BK4819_ReadRegister(0x47);
	RADIO_ProbeListen(0);
	BK4819_WriteRegister(0x47, af);
}

// 12.5 kHz. On a weak signal the chip narrows its filter by bits 9-11: the usual 0x4048 to 1.7 kHz, less than DMR swings (1.9 kHz).
// To 2.5 kHz a base station at -130 to -126 dBm came with a fifth fewer wrong bits (one NRF radio, 2026-12-26).
#define FILTER 0x4448u
static void listen(uint32_t f)
{
	if (!s_on) {
		RADIO_ProbeBegin();
		s_keep2b = BK4819_ReadRegister(0x2B);
		s_keep43 = BK4819_ReadRegister(0x43);
		s_keep48 = BK4819_ReadRegister(0x48);
	}
	s_on = true;
	s_freq = f;
	hear(f);
	BK4819_WriteRegister(0x2B, (uint16_t)(s_keep2b | 0x0700u));   // the receive filters off
	BK4819_WriteRegister(0x43, FILTER);
	BK4819_WriteRegister(0x48, 0xB3B0);                  // the chip's own sound down (its DAC gain 0): the raw signal hardly heard,
}                                                        // the decoded voice over it; the wire still decodes

static void quiet(void)
{
	if (!s_on)
		return;
	BK4819_WriteRegister(0x2B, s_keep2b);
	BK4819_WriteRegister(0x43, s_keep43);
	BK4819_WriteRegister(0x48, s_keep48);
	RADIO_ProbeEnd();
	s_on = false;
}

static int16_t dbm(void)
{
	return (int16_t)((int)(BK4819_ReadRegister(0x67) & 0x1FFu) / 2 - 160);
}

static void stop(void)
{
	if (s_run) {
		WIRE_Stop();
		quiet();
		s_run = false;
	}
	s_scan = false;
	s_follow = false;
	if (s_sound)
		s_feed = false, FMRX_PcmStop();
	s_sound = false;
}

static bool start(uint32_t f)
{
	stop();
	if (!s_rx)
		return false;
	listen(f);
	fresh();
	if (!WIRE_Start(tap)) {
		quiet();
		return false;
	}
	s_run = true;
	return true;
}

// the memory channels in DMR's usual bands, one after the other; 0: none
static uint32_t chan_next(void)
{
	Channel_t c;

	for (unsigned k = 0; k < CHANNEL_COUNT; k++) {
		int m = CHANNEL_Next(s_chan, 1);
		if (m < 0)
			return 0;
		s_chan = m;
		if (CHANNEL_Load((uint16_t)m, &c) && ((c.rx >= 13600000u && c.rx <= 17400000u) || (c.rx >= 40000000u && c.rx <= 48000000u)))
			return c.rx;
	}
	return 0;
}

static bool scan_go(void)                                // on to the next channel
{
	uint32_t f = chan_next();

	if (!f)
		return false;
	listen(f);
	fresh();
	s_since = ms();
	s_talk = 0;
	return true;
}

static void scan_step(void)
{
	uint32_t now = ms(), t = now - s_since;

	if (gDmr.t[0].voice || gDmr.t[1].voice) {            // someone talks: stay, and 4 s after
		s_talk = now ? now : 1u;
		return;
	}
	if (s_talk) {
		if (now - s_talk > 4000u)
			scan_go();
		return;
	}
	if ((t > 120u && dbm() < LINE) || (t > 500u && !gDmr.syncs) || t > 1500u)
		scan_go();
}

// ---- following a trunked system ----
static uint32_t map_get(uint16_t ch)
{
	for (unsigned i = 0; i < s_nmap; i++)
		if (s_map[i].ch == ch)
			return s_map[i].f;
	return 0;
}

static void map_put(uint16_t ch, uint32_t f)
{
	unsigned i;

	for (i = 0; i < s_nmap && s_map[i].ch != ch; i++)
		;
	if (i == s_nmap) {
		if (s_nmap < NMAP)
			s_nmap++;
		else
			i = s_mapi++ % NMAP;
	}
	s_map[i].ch = ch;
	s_map[i].f = f;
}

static void tune(uint32_t f)
{
	listen(f);
	fresh();
	s_t = s_sync_ms = ms();
}

static void go_home(void)
{
	s_state = HOME;
	if (s_freq != s_homef)
		tune(s_homef);
	s_cur = NONE;
}

static bool other_call(void)                             // someone else talks where the call's slot would be: not here
{
	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *o = &gDmr.t[t];
		if (o->voice && o->known && o->slot == s_wslot && !same(o->dst))
			return true;
	}
	return false;
}

static bool on_call(void)                                // the call hunted for is here
{
	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *o = &gDmr.t[t];
		if (o->voice && o->known && same(o->dst) && (!s_wslot || !o->slot || o->slot == s_wslot))
			return true;
	}
	return false;
}

static void hunt_next(void)                              // the next memory channel; the whole round seen: give up
{
	uint32_t f = chan_next();

	while (f == s_homef && s_chan != s_first) {          // the call isn't where its grant was heard
		if (s_first < 0)
			s_first = s_chan;
		f = chan_next();
	}

	if (!f || s_chan == s_first || ms() - s_hunt_t > 8000u) {
		s_skip = s_dst;                                  // not found: leave this group alone a while
		s_skip_ms = ms();
		go_home();
		return;
	}
	if (s_first < 0)
		s_first = s_chan;
	tune(f);
}

// a call on channel ch (its frequency f, or 0): go there, or look for it
static void take(uint16_t ch, uint32_t dst, unsigned slot, uint32_t f)
{
	if (dst == s_skip && ms() - s_skip_ms < 6000u)
		return;
	s_ch = ch;
	s_dst = dst;
	s_wslot = (uint8_t)slot;
	s_used_map = s_got = false;
	if (f < 1800000u || f > 130000000u) {
		f = map_get(ch);
		s_used_map = f != 0u;
	} else
		map_put(ch, f);
	s_t = s_heard = s_hunt_t = ms();
	if (f) {
		s_state = CALL;
		s_followed++;
		if (f != s_freq)
			tune(f);
	} else {
		s_state = HUNT;                                  // here first: a Capacity Plus call may be on this very repeater
		s_chan = -1;
		s_first = -1;
		if (s_sys != DMR_CAPPLUS)                        // a control channel carries no calls
			hunt_next();
	}
}

static void capacity(void)                               // the status: learn where we are, move with the rest channel, take a call
{
	const DmrCap_t *c = &gDmr.cap;
	bool busy = gDmr.t[0].voice || gDmr.t[1].voice;

	s_rest = c->rest;
	for (unsigned i = 0; i < c->n; i++) {
		unsigned rep = (c->lsn[i] - 1u) / 2u + 1u, slot = (c->lsn[i] - 1u) % 2u + 1u;
		for (unsigned t = 0; t < 2u; t++)
			if (gDmr.t[t].voice && gDmr.t[t].known && gDmr.t[t].slot == slot && (gDmr.t[t].dst & 255u) == c->tg[i])
				map_put((uint16_t)rep, s_freq);
	}
	if (busy)                                            // someone to hear right here
		return;
	if (c->rest) {
		uint32_t f = map_get((uint16_t)((c->rest - 1u) / 2u + 1u));
		if (f && f != s_homef) {
			s_homef = f;
			tune(f);
			return;
		}
	}
	for (unsigned i = 0; i < c->n; i++) {
		unsigned rep = (c->lsn[i] - 1u) / 2u + 1u;
		if (map_get((uint16_t)rep) == s_freq)
			continue;
		take((uint16_t)rep, c->tg[i], (c->lsn[i] - 1u) % 2u + 1u, 0);
		if (s_state != HOME)
			return;
	}
}

static void follow_step(void)
{
	uint32_t now = ms();

	if (gDmr.syncs != s_syncs) {
		s_syncs = gDmr.syncs;
		s_sync_ms = now;
	}
	switch (s_state) {
	case HOME:
		if (gDmr.grant.seq != s_grants) {
			const DmrGrant_t *g = &gDmr.grant;
			s_grants = g->seq;
			take(g->ch, g->dst, g->slot, g->freq);
		} else if (gDmr.cap.seq != s_caps && now - s_t > 400u) {
			s_caps = gDmr.cap.seq;
			capacity();
		} else if (s_sys == DMR_CAPPLUS && now - s_sync_ms > 3000u && s_nmap) {   // the rest channel gone quiet: try another repeater
			s_homef = s_map[s_mapi++ % s_nmap].f;
			tune(s_homef);
		}
		break;
	case HUNT: {
		uint32_t t = now - s_t;
		if (on_call()) {
			map_put(s_ch, s_freq);
			s_state = CALL;
			s_followed++;
			s_heard = now;
			s_got = true;
		} else if ((t > 120u && dbm() < LINE) || (t > 300u && !gDmr.syncs) || other_call() || t > 900u)
			hunt_next();
		break;
	}
	default:
		if (on_call()) {
			s_heard = now;
			s_got = true;
		} else if (now - s_heard > (s_got ? 1500u : 2000u)) {
			if (s_used_map && !s_got) {          // nothing of it where we thought: forget that
				map_put(s_ch, 0);
				s_skip = s_dst;
				s_skip_ms = now;
			}
			go_home();
		}
	}
}

static void follow_start(void)
{
	if (!start(gVfo.freq))
		return;
	s_follow = true;
	s_state = HOME;
	s_homef = s_freq;
	s_t = s_sync_ms = ms();
	s_skip = 0;
}

// ---- from the PC ----
static const char *num(const char *s, uint32_t *v)
{
	while (*s == ' ')
		s++;
	for (*v = 0; *s >= '0' && *s <= '9'; s++)
		*v = *v * 10u + (uint32_t)(*s - '0');
	return s;
}

static void totals(void)
{
	char b[320], *o;                                  // counts that run on pass 130 characters

	o = PutInt(Put(b, "@n syncs "), (int)gDmr.syncs);
	o = PutInt(Put(o, " voice "), (int)gDmr.vsync);
	o = PutInt(Put(o, " data "), (int)gDmr.dsync);
	o = PutInt(Put(o, " st "), (int)gDmr.st_ok);
	o = PutInt(Put(o, " emb "), (int)gDmr.emb_ok);
	o = PutInt(Put(o, " bad "), (int)gDmr.emb_bad);
	o = PutInt(Put(o, " lc "), (int)gDmr.lc_ok);
	o = PutInt(Put(o, " bad "), (int)gDmr.lc_bad);
	o = PutInt(Put(o, " cc "), gDmr.cc == 0xFF ? -1 : gDmr.cc);
	o = PutInt(Put(o, " inv "), gDmr.inv);
	o = PutInt(Put(o, " dev "), (int)gDmr.dev);
	o = PutInt(Put(o, " mid "), (int)gDmr.mid);
	PutInt(Put(o, " lost "), (int)gDmr.lost);
	MON_Line(b);
	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *s = &gDmr.t[t];
		o = PutInt(Put(b, "@t slot "), s->slot);
		o = PutInt(Put(o, " from "), (int)s->src);
		o = PutInt(Put(o, " to "), (int)s->dst);
		o = PutInt(Put(o, " group "), s->group);
		o = PutInt(Put(o, " enc "), s->enc);
		PutInt(Put(o, " calls "), (int)s->calls);
		MON_Line(b);
	}
	o = PutInt(Put(b, "@s sys "), gDmr.sys);
	o = PutInt(Put(o, " code "), gDmr.syscode);
	o = PutInt(Put(o, " grants "), (int)gDmr.grant.seq);
	o = PutInt(Put(o, " ch "), gDmr.grant.ch);
	o = PutInt(Put(o, " dst "), (int)gDmr.grant.dst);
	o = PutInt(Put(o, " cap "), (int)gDmr.cap.seq);
	o = PutInt(Put(o, " rest "), gDmr.cap.rest);
	o = PutInt(Put(o, " blocks "), (int)gDmr.blocks);
	o = PutInt(Put(o, " msgs "), (int)gDmr.msgs);
	o = PutInt(Put(o, " bad "), (int)gDmr.msg_bad);
	PutInt(Put(o, " followed "), (int)s_followed);
	MON_Line(b);
	o = PutInt(Put(b, "@o frames "), (int)s_nvoice);
	o = PutInt(Put(o, " us "), s_nvoice ? (int)(s_vus_sum / s_nvoice) : 0);
	o = PutInt(Put(o, " max "), (int)s_vus_max);
	o = PutInt(Put(o, " vlost "), (int)s_vlost);
	PutInt(Put(o, " on "), s_play);
	MON_Line(b);
}

static bool command(const char *c)
{
	char b[40];
	uint32_t v;

	switch (*c) {
	case 'f':
		num(c + 1, &v);
		if (v < 1800000u || v > 130000000u || !s_rx)
			return false;
		stop();
		listen(v);
		PutInt(Put(b, "@f "), (int)v);
		MON_Line(b);
		return true;
	case 'x':
		stop();
		quiet();
		MON_Line("@x");
		return true;
	case 'l': {
		num(c + 1, &v);
		if (v < 1u || v > 40u || !s_rx)
			return false;
		uint32_t f = s_on ? s_freq : gVfo.freq;
		if (!start(f))
			return false;
		for (uint32_t t0 = ms(); ms() - t0 < v * 1000u;) {
			DMR_Poll();
			sound();
			SYSTEM_WatchdogClear();
		}
		WIRE_Stop();                                     // the receiver stays on f
		s_run = false;
		totals();
		return true;
	}
	case 's':
		totals();
		return true;
	case 'm': {
		char l[130], *o;
		harvest();
		for (unsigned i = 0; s_log && i < NLOG && i < s_nlog; i++) {
			o = PutInt(Put(l, "@m from "), (int)s_log[i].src);
			o = PutInt(Put(o, " to "), (int)s_log[i].dst);
			Put(Put(o, " "), s_log[i].text);
			MON_Line(l);
		}
		MON_Line("@m done");
		return true;
	}
	case 'p':
		s_stream = !s_stream;
		MON_Line(s_stream ? "@p on" : "@p off");
		return true;
	case 'o':
		s_play = !s_play;
		MON_Line(s_play ? "@o voice on" : "@o voice off");
		return true;
	}
	return false;
}

// ---- as a mode of the main screen (MODULATION: this app's name) ----
// The system enters the app with gAppMode set (the main screen's frequency, already tuned) and leaves it at once; it then goes on
// here in the background: the wire's samples through the decoder, the voice on the speaker. Ended (tick(false)) when another app
// opens or the side, its mode or frequency changes; the radio's own settings back with RADIO_Apply.
static uint32_t s_vm_ms, s_said[2], s_al_ms[2], s_vm_msgs;
static uint8_t  s_al_n[2];

static void vm_say(char *b, uint16_t color)
{
	b[21] = 0;                                           // the line holds 21
	APP_ModeSay(b, color);
}

static void vm_who(void)                                 // who talks, on the main screen once a call; again with the name they send
{
	char b[320], *p;

	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *o = &gDmr.t[t];
		if (!o->voice || !o->known)
			continue;
		uint8_t n = 0;
		while (o->alias[n])
			n++;
		if (n != s_al_n[t]) {                            // the name comes in pieces: wait until it stops growing
			s_al_n[t] = n;
			s_al_ms[t] = ms();
		}
		bool named = n && ms() - s_al_ms[t] > 1500u;
		uint32_t now = (o->dst * 2654435761u) ^ o->src ^ (o->enc ? 0x80000000u : 0u) ^ (named ? 0x40000000u : 0u);
		if (now == s_said[t])
			continue;
		s_said[t] = now;
		p = PutInt(Put(b, o->group ? "TG " : "TO "), (int)o->dst);
		if (o->enc)
			Put(p, " ENC");
		else if (named)
			Put(Put(p, " "), o->alias);
		else
			PutInt(Put(p, " BY "), (int)o->src);
		vm_say(b, o->enc ? COLOR_WARN : COLOR_INFO);
	}
	if (gDmr.msgs != s_vm_msgs) {                        // a text message: its beginning
		const DmrMsg_t *m = DMR_Msg(0);
		s_vm_msgs = gDmr.msgs;
		if (m) {
			Put(Put(PutInt(Put(b, "MSG "), (int)m->src), ": "), m->text);
			vm_say(b, COLOR_WARN);
		}
	}
}

static void vm_regs(void)                                // the receive filters off, 12.5 kHz, the chip's own sound down; again after the radio
{
	uint16_t r = BK4819_ReadRegister(0x2B);

	if ((r & 0x0700u) != 0x0700u)
		BK4819_WriteRegister(0x2B, (uint16_t)(r | 0x0700u));
	if (BK4819_ReadRegister(0x43) != FILTER)
		BK4819_WriteRegister(0x43, FILTER);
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

static void vm_end(void)
{
	if (!s_vmode)
		return;
	WIRE_Stop();
	buffers_free();
	RADIO_Apply();
	s_vmode = false;
}

static void vm_tick(bool run)
{
	if (!run) {
		vm_end();
		return;
	}
	vm_open();
	DMR_Poll();
	sound();
	vm_who();
	if (ms() - s_vm_ms >= 250u) {
		s_vm_ms = ms();
		vm_regs();
		sound_end();
		for (unsigned t = 0; t < 2u; t++)
			if (!gDmr.t[t].voice)
				s_said[t] = 0;                           // the call is over: the next one is said again
	}
}

static void vm_start(void)
{
	s_play = true;
	s_want = 0;
	s_vm_msgs = 0;
	if (!buffers()) {
		buffers_free();
		return;
	}
	vm_regs();
	vm_open();
	if (!WIRE_Start(tap)) {
		buffers_free();
		RADIO_Apply();
		return;
	}
	s_vm_ms = ms();
	s_said[0] = s_said[1] = 0;
	s_vmode = true;
}

// the last call heard in each slot, and when
static struct { uint32_t at, src, dst; bool any, group; } s_last[2];

static void remember(void)
{
	for (unsigned t = 0; t < 2u; t++) {
		const DmrSlot_t *o = &gDmr.t[t];
		unsigned n = o->slot - 1u;
		if (n > 1u || !o->voice)
			continue;
		if (o->known)
			s_last[n].src = o->src, s_last[n].dst = o->dst, s_last[n].group = o->group;
		else if (!s_last[n].any || ms() - s_last[n].at > 2000u)
			s_last[n].src = 0;                           // another call, and not known yet whose
		s_last[n].any = true;
		s_last[n].at = ms();
	}
}

static void ago(char *b, uint32_t at)
{
	int t = (int)((ms() - at) / 1000u);

	b = Put(b, "  ");
	if (t >= 3600)
		b = Put(PutInt(b, t / 3600), " H "), t %= 3600;
	Put(t < 60 && b[-2] != 'H' ? Put(PutInt(b, t), " SEC") : Put(PutInt(b, t / 60), " MIN"), " AGO");
}

// ---- on the radio ----
static void enter(void)
{
	s_last[0].any = s_last[1].any = false;
	s_on = s_run = s_scan = s_vmode = s_follow = false;
	s_page = s_back = s_nmap = s_mapi = s_sys = 0;
	s_followed = 0;
	s_stream = false;
	s_play = true;
	s_want = 0;
	s_chan = -1;
	s_row = 0;
	s_next = 0;
	if (gAppMode) {                                      // as the main screen's mode
		vm_start();
		return;
	}
	APP_HoldSaves(true);
	APP_OwnSide();
	if (!buffers())
		buffers_free();
	gMonApp = command;
}

static void leave(void)
{
	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	stop();
	gMonApp = 0;
	quiet();
	buffers_free();
	APP_HoldSaves(false);
}

static AppsResult_t key(KEY_Code_t k)
{
	s_row = 0;
	if (k == KEY_4) {
		s_page = !s_page;
		s_back = 0;
	} else if (s_page && (k == KEY_UP || k == KEY_DOWN)) {
		if (k == KEY_UP && s_back + 1u < NLOG && s_back + 1u < s_nlog)
			s_back++;
		else if (k == KEY_DOWN && s_back)
			s_back--;
	} else if (k == KEY_ACT_EXIT) {
		if (s_page)
			s_page = 0;
		else if (!s_run)
			return APPS_EXIT;
		else
			stop();
	} else if (k == KEY_ACT_MENU) {
		if (s_run)
			stop();
		else
			start(gVfo.freq);
	} else if (k == KEY_UP || k == KEY_DOWN) {           // tune: the next channel or frequency step, as on the main screen
		bool was = s_run && !s_scan && !s_follow;
		stop();
		s_last[0].any = s_last[1].any = false;
		APP_Step(k == KEY_UP ? 1 : -1);
		if (was)
			start(gVfo.freq);
	} else if (k == KEY_1) {
		if (s_scan)
			stop();
		else if (start(gVfo.freq)) {
			s_chan = -1;
			s_scan = scan_go();
			if (!s_scan)
				stop();                                  // no memory channels to scan
		}
	} else if (k == KEY_2) {
		s_want = (uint8_t)((s_want + 1u) % 3u);
		s_cur = NONE;
		s_vin = s_vout;
	} else if (k == KEY_3) {
		if (s_follow)
			stop();
		else
			follow_start();
	}
	return APPS_STAY;
}

static char *fq(char *o, uint32_t f)                     // 45012500 -> "450.12500"
{
	uint32_t r = f % 100000u, d = 10000u;

	o = PutInt(o, (int)(f / 100000u));
	*o++ = '.';
	for (; d; d /= 10u)
		*o++ = (char)('0' + r / d % 10u);
	*o = 0;
	return o;
}

// the decoder's track that is slot n; before the slot numbers are known, the tracks in turn
static const DmrSlot_t *slot(unsigned n)
{
	for (unsigned t = 0; t < 2u; t++)
		if (gDmr.t[t].slot == n)
			return &gDmr.t[t];
	const DmrSlot_t *o = &gDmr.t[n - 1u];
	return o->slot ? 0 : o;
}

static void trunk_line(char *b)
{
	char *p;

	if (s_sys == DMR_TIER3) {
		p = PutInt(Put(b, "TIER3 "), gDmr.syscode);
		if (s_follow)
			PutInt(Put(p, " CALLS "), (int)s_followed);
	} else if (s_sys == DMR_CAPPLUS) {
		p = PutInt(Put(b, "CAP+ REST "), s_rest);
		if (s_follow)
			PutInt(Put(p, " CALLS "), (int)s_followed);
	} else if (s_sys == DMR_CONPLUS) {
		p = Put(b, "CON+");
		if (s_follow)
			PutInt(Put(p, " CALLS "), (int)s_followed);
	} else if (s_follow)
		Put(b, "NO TRUNKING HEARD");
	else if (s_run && gDmr.errs) {                       // how well the last voice came in, to find a better place by
		unsigned e = gDmr.errs - 1u;
		Put(PutInt(Put(b, e < 6u ? "VOICE GOOD " : e < 9u ? "VOICE FAIR " : "VOICE WEAK "), (int)e), "% BAD");
	} else if (s_run)
		PutInt(Put(PutInt(Put(b, "SYNC "), (int)gDmr.syncs), " VOICE "), (int)gDmr.voice);
}

static void message_row(char *b, uint16_t *color)
{
	const DmrMsg_t *m = s_log && s_back < s_nlog ? &s_log[s_back] : 0;

	if (s_row == 0u) {
		if (m)
			PutInt(Put(PutInt(Put(b, "MESSAGE "), s_back + 1), " OF "), s_nlog < NLOG ? (int)s_nlog : (int)NLOG);
		else
			Put(b, "NO MESSAGES YET");
	} else if (s_row == 9u) {
		Put(b, "UP DN OLDER  4:BACK");
		*color = COLOR_DIM;
	} else if (!m)
		return;
	else if (s_row == 1u)
		PutInt(Put(b, "FROM "), (int)m->src);
	else if (s_row == 2u)
		PutInt(Put(b, m->group ? "TO TG " : "TO "), (int)m->dst);
	else if (s_row >= 4u) {                              // the text, 21 letters a row
		unsigned at = (s_row - 4u) * 21u, i = 0;
		for (unsigned n = 0; m->text[n]; n++)
			if (n >= at && i < 21u)
				b[i++] = m->text[n];
		b[i] = 0;
		*color = COLOR_INFO;
	}
}

static void main_row(char *b, uint16_t *color)
{
	char *p;

	switch (s_row) {
	case 0:
		Put(fq(b, s_run ? s_freq : gVfo.freq), s_follow ? (s_state == HOME ? " TRUNK" : s_state == HUNT ? " FIND" : " CALL") :
		    s_scan ? " SCAN" : s_run ? " RX" : "");
		break;
	case 1:
		if (!s_rx) {
			Put(b, "NO ROOM");
			*color = COLOR_WARN;
		} else if (s_run) {
			p = gDmr.cc == 0xFF ? Put(b, "CC -") : PutInt(Put(b, "CC "), gDmr.cc);
			p = PutInt(Put(p, "  "), dbm());
			Put(p, s_follow ? "DBM" : s_want == 0u ? "DBM  BOTH" : s_want == 1u ? "DBM  SL 1" : "DBM  SL 2");
		} else
			Put(b, "MENU: LISTEN");
		break;
	case 2: case 5: {
		unsigned n = s_row == 2u ? 1u : 2u;
		const DmrSlot_t *o = slot(n);
		p = Put(PutInt(b, (int)n), " ");
		if (!s_run || !o || !o->on) {
			Put(p, "-");
			*color = COLOR_DIM;
		} else if (o->voice) {
			p = Put(p, o->enc ? "ENC  " : o->emerg ? "EMRG " : "VOICE");
			*color = o->enc || o->emerg ? COLOR_WARN : COLOR_RX;
		} else {
			p = Put(p, "IDLE ");
			*color = COLOR_DIM;
		}
		if (s_run && o && o->known)
			PutInt(Put(p, o->group ? " TG " : " TO "), (int)o->dst);
		break;
	}
	case 3: case 4: case 6: case 7: {
		unsigned n = s_row < 5u ? 0u : 1u;
		bool who = s_row == 3u || s_row == 6u;
		const DmrSlot_t *o = slot(n + 1u);
		if (s_last[n].any && !(s_run && o && (o->voice || (who && o->known)))) {   // no call now: the last one
			*color = COLOR_DIM;
			if (!who)
				ago(b, s_last[n].at);
			else if (s_last[n].src)
				PutInt(Put(PutInt(Put(b, s_last[n].group ? "TG " : "TO "), (int)s_last[n].dst), " FROM "), (int)s_last[n].src);
			break;
		}
		if (!s_run || !o || !o->known)
			break;
		if (who)
			PutInt(Put(b, "  FROM "), (int)o->src);
		else {
			unsigned i = 2;
			b[0] = b[1] = ' ';
			for (unsigned n = 0; o->alias[n] && i < 21u; n++)
				b[i++] = o->alias[n];
			b[i] = 0;
		}
		*color = o->voice ? COLOR_TEXT : COLOR_DIM;      // dim: the last call
		break;
	}
	case 8:
		trunk_line(b);
		*color = COLOR_INFO;
		break;
	case 9:
		if (s_nlog)
			PutInt(Put(b, "4: MESSAGES "), (int)s_nlog);
		else
			Put(b, "1SCAN 2SLOT 3TRUNK");
		*color = COLOR_DIM;
		break;
	}
}

static AppsResult_t tick(bool full)
{
	char b[48];
	uint16_t color = COLOR_TEXT;

	if (full) {
		Clear("DMR", "RX ONLY");
		s_row = 0;
	}
	if (s_run) {                                         // listening: what came since the last tick, the voice made
		DMR_Poll();
		sound();
		sound_end();
		harvest();
		remember();
		if (gDmr.sys)
			s_sys = gDmr.sys;
		if (s_scan)
			scan_step();
		else if (s_follow)
			follow_step();
	}
	if (s_row >= 10u) {                                  // a row a tick, the screen round again every 400 ms
		if (ms() - s_next < 400u)
			return APPS_STAY;
		s_next = ms();
		s_row = 0;
	}
	b[0] = 0;
	if (s_page)
		message_row(b, &color);
	else
		main_row(b, &color);
	b[21] = 0;
	Print(s_row, b, color);
	s_row++;
	return APPS_STAY;
}

USER_APP_RX("DMR", enter, key, tick, leave,
            "MENU  LISTEN/STOP\nUP/DN  TUNE\n1  SCAN CHANNELS\n2  SLOT TO HEAR\n3  FOLLOW TRUNKING\n4  TEXT MESSAGES\nEXIT  STOP/LEAVE\nNEEDS THE RX WIRE");
