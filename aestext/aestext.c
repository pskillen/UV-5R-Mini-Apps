// AES TEXT: encrypted text in servers and channels, with the AES hardware in the radio's processor. A password makes a server with ten channels; the radio follows every server it joined. Not tried on a radio.
//
// Research only, to try the AES block and the BK4819's modem out: it says so and waits for a key before it does anything, starts
// with low power, and refuses to work if the AES block gives a wrong answer to a known block. docs/TEXT.md has the packets and
// what they do not protect against.
//
// A server is a key made from a password, with a name that only this radio uses. Each of its channels has keys of its own. All
// servers are on one memory channel and at one speed, so one receiver hears them all: a packet is tried with every
// channel's key. The memory channel is picked at the first start (the app does not go on before it is) and in SETTINGS; the
// side's own frequency, VFO or channel, is never used, for listening or for sending: while the app is open the side stands on
// the picked channel, with its transmit frequency, tones and width (always FM), and gets its own back after. Nothing is sent
// while somebody else is on the channel: it is listened to first, and a message waits. Everyone who reads a message answers with the radio's name; 4 asks the others for messages that were missed.
// The servers (names and keys, never passwords) are kept in the external flash; the messages only while the app is open.
#include "app/userapp.h"
#include "app/monitor.h"
#include "app/scratch.h"
#include "driver/bk4819.h"
#include "driver/extflash.h"
#include "radio/txt.h"
#include "store/calib.h"
#include "store/channels.h"
#include "store/name.h"
#include "radio/txt.c"
#include "radio/txtaes.c"
#include "driver/aes.c"

#define SERVERS  6
#define CHANS    ((int)TXA_ROOMS)
#define SNAME    10                   // characters in a server's name
#define TYPED    64                   // in a message
#define FULL     ((int)NAME_LEN + 1 + TYPED)
#define MSGS     40
#define SHOWN    4                    // two rows each
#define SEEN     16
#define ASK      ((int)TXA_BODY / 2)  // messages one says it has
#define BUSY_RAW 120u                 // RSSI, -100 dBm: somebody is there, never less than this
#define BUSY_OVER 20u                 // ... and at least this far (10 dB) above the radio's own noise floor
#define HOLD_MS  600u                 // a reply waits this long for a quiet channel, then goes anyway
#define LISTEN_MS 300u                // the channel is quiet this long before a transmission

typedef struct { uint8_t state, from, id, srv, ch; bool fresh; char text[FULL + 1]; } Msg_t;
enum { M_IN, M_SENDING, M_DELIVERED, M_FAILED };
typedef struct { bool used; char name[SNAME + 1]; uint8_t key[16]; } Server_t;

typedef struct {                      // in the scratch RAM
	Server_t  srv[SERVERS];
	TxaKeys_t keys[SERVERS][TXA_ROOMS];
	Msg_t     msg[MSGS];              // newest first
	uint8_t   pkt[TXA_PARTS][TXT_LEN];
	char      in[TXA_PARTS][TXA_CHARS + 1];
	char      edit[FULL + 1], note[24];
} Work_t;
_Static_assert(sizeof(Work_t) <= SCRATCH_LEN, "too much RAM");
_Static_assert(FULL <= (int)(TXA_PARTS * TXA_CHARS), "a message fits its parts");

enum { V_BROKEN, V_WARN, V_SERVERS, V_CHANS, V_CHAT, V_READ, V_WRITE, V_SET, V_PASS, V_SNAME, V_NAME, V_LEAVE, V_PICK };

// slow to fast. REG_72 is baud * 10.32444; bits 3-1 of REG_58 the receive filter (0 for 1200 baud, 3 for 2400)
static const struct { uint16_t baud, r72, r58; } SPEED[] = {
	{ 150, 1549, 0x0301 }, { 300, 3097, 0x0301 }, { 450, 4646, 0x0301 }, { 1200, 12389, 0x0301 }, { 2400, 24779, 0x0307 }, { 4800, 49557, 0x0307 },
};
#define SPEEDS ((uint8_t)(sizeof SPEED / sizeof SPEED[0]))
static const uint16_t LEAD[] = { 500, 1000, 2000, 0 };
enum { S_SPEED, S_POWER, S_LEAD, S_CHAN, S_NAME, SETS };

static Work_t     *W;
static TextEntry_t s_te;
static uint8_t     s_view, s_back, s_srv, s_ch, s_row, s_set, s_speed, s_lead;
static bool        s_high, s_dirty, s_full;
static int         s_n, s_sel, s_top;
static const char *s_say;
static uint32_t    s_say_at;
// the modem
static uint16_t    s_rx[16], s_rx_ms;
static uint8_t     s_rx_n;
static bool        s_rx_on;
static int16_t     s_offset, s_learned;
// the memory channel everything is on
static uint16_t    s_cnum;
static uint32_t    s_cfreq;          // its receive frequency in 10 Hz units; only good when s_cset
static bool        s_cset;           // false until one is picked: nothing is heard or sent before
static Vfo_t       s_own;            // the side's own settings while it stands on the channel
static bool        s_onch;
static int         s_pick;           // the one on the picking screen, -1: none in the radio's bands
static uint32_t    s_pick_f;
static uint16_t    s_syncs, s_good, s_bad, s_air_ms, s_lead_ms;
// sending
static uint8_t     s_me, s_id, s_tries, s_parts;
static uint32_t    s_near;           // when somebody was heard, who has the app open
static bool        s_waiting, s_call;       // s_call: the others' radios are still to be called for the one on its way
static uint16_t    s_wait_ms, s_busy_ms;
// who answered the last one sent
static uint8_t     s_heard, s_heard_by[6], s_heard_srv, s_heard_ch;
static char        s_heard_name[NAME_LEN + 1];
// the answer to send
static uint8_t     s_re_to, s_re_id, s_re_srv, s_re_ch;
static uint16_t    s_re_ms, s_re_old, s_hold;
static uint16_t    s_floor, s_up_ms, s_over_ms, s_over_min, s_low_ms;   // this radio's noise floor, RSSI x 64 (0: not measured yet), and how it is learned
// a message coming in
static uint8_t     s_in_from, s_in_id, s_in_have, s_in_total, s_in_srv, s_in_ch;
// the last ones taken, so that one sent again is answered but not shown again
static struct { uint8_t from, id, srv, ch; } s_seen[SEEN];
static uint8_t     s_seen_at;
// messages somebody misses, to be passed on
static uint8_t     s_want_from[ASK], s_want_id[ASK], s_wants, s_want_srv, s_want_ch;
static uint16_t    s_want_ms;

static uint32_t rnd(void)                     // the chip's random number generator and the clock
{
	return (uint32_t)Random(0x10000) << 16 | (uint32_t)Random(0x10000);
}

static void say(const char *t)
{
	s_say = t;
	s_say_at = gAppsUptimeMs;
	s_dirty = true;
}

static void event(const char *t)
{
#if MON_ENABLE
	MON_Event("text", t);
#else
	(void)t;
#endif
}

static bool same(const uint8_t *a, const uint8_t *b, unsigned n)
{
	uint8_t d = 0;

	while (n--)
		d |= (uint8_t)(a[n] ^ b[n]);
	return !d;
}

// ------------------------------------------------------------------ the memory channel
static bool chan_ok(uint16_t n, uint32_t *f)  // a memory channel that is there, in the radio's VHF or UHF
{
	Channel_t c;

	if (n >= CHANNEL_COUNT || !CHANNEL_Load(n, &c))
		return false;
	if (!((c.rx >= 13600000u && c.rx <= 17400000u) || (c.rx >= 40000000u && c.rx <= 48000000u)))
		return false;
	*f = c.rx;
	return true;
}

static void pick_step(int dir)                // the next memory channel in those bands, up or down; stays if there is none
{
	uint32_t f;
	int n = s_pick;

	if (n < 0)
		dir = 1;
	for (unsigned k = 0; k < CHANNEL_COUNT; k++) {
		n = CHANNEL_Next(n, dir);
		if (n < 0)
			return;
		if (chan_ok((uint16_t)n, &f)) {
			s_pick = n;
			s_pick_f = f;
			return;
		}
	}
}

static void pick_start(void)                  // on the chosen one, or on the first there is
{
	s_pick = -1;
	s_pick_f = 0;
	if (s_cset && chan_ok(s_cnum, &s_pick_f))
		s_pick = s_cnum;
	else
		pick_step(1);
}

#define SILENT 2541u                          // squelch only on CTCSS 254.1 Hz: it stays shut, the modem listens all the same

// The side stands on the picked channel while the app has it, so that every check, the band's switches and the frequency of a
// transmission are the channel's own. Nothing of it is saved to the side.
static void chan_enter(void)
{
	Channel_t c;

	s_floor = s_up_ms = s_over_ms = s_low_ms = s_hold = 0;      // the new channel has its own noise
	if (!CHANNEL_Load(s_cnum, &c))
		return;
	if (!s_onch) {
		APP_OwnSide();
		s_own = gVfo;
		APP_HoldSaves(true);
		s_onch = true;
	}
	gVfo.freq = c.rx;
	gVfo.tx_freq = c.tx;
	gVfo.rx_only = c.tx == 0;
	gVfo.rx_tone = SILENT;                    // the speaker stays off: the packets carry no tone
	gVfo.tx_tone = c.tx_tone;
	gVfo.narrow = c.narrow;
	gVfo.mod = MOD_FM;                        // the packets are FM
	gVfo.wfm = false;
	gVfo.ptt_id = 0;
	gVfo.squelch = s_own.squelch ? s_own.squelch : 3u;   // never open: it says whether somebody is there (the side's own: Channel_t.squelch is not in systems before 1.0.14)
	RADIO_Apply();
}

static void chan_leave(void)
{
	if (!s_onch)
		return;
	s_own.volume = gVfo.volume;
	gVfo = s_own;
	s_onch = false;
	RADIO_Apply();
	APP_HoldSaves(false);
}

// ------------------------------------------------------------------ the servers
// Records of 32 bytes in the external flash after the radio's name (store/name.h): servers in 1 to 6, the settings in 7.
#define REC(i) (STORE_LO + 32u * (uint32_t)(i))
#define AT_SET (SERVERS + 1)

static uint8_t sum_of(const uint8_t *r)
{
	uint8_t s = 0x5A;

	for (int i = 0; i < 27; i++)
		s = (uint8_t)(s + r[i]);
	return s;
}

static bool rec_read(int i, uint8_t kind, uint8_t *r)
{
	EXTFLASH_Read(REC(i), r, 32);
	return r[0] == kind && r[27] == sum_of(r);
}

static bool rec_write(int i, uint8_t *r)
{
	r[27] = sum_of(r);
	return gAppsFlashOk && STORE_Put(REC(i), r) == 0;
}

static void rooms_of(int s)
{
	for (int c = 0; c < CHANS; c++)
		TXA_Room(AES_Encrypt, W->srv[s].key, (uint8_t)c, &W->keys[s][c]);
}

static void servers_load(void)
{
	uint8_t r[32];

	for (int s = 0; s < SERVERS; s++)
		if (gAppsFlashOk && rec_read(1 + s, 0xA5, r)) {
			memcpy(W->srv[s].name, r + 1, SNAME);
			memcpy(W->srv[s].key, r + 11, 16);
			W->srv[s].used = true;
			rooms_of(s);
		}
	if (gAppsFlashOk && rec_read(AT_SET, 0xA6, r) && r[1] < SPEEDS && r[2] < 4) {
		s_speed = r[1];
		s_lead = r[2];
		if (r[5] == 1u && chan_ok((uint16_t)(r[3] | r[4] << 8), &s_cfreq)) {   // gone or changed since: picked again
			s_cnum = (uint16_t)(r[3] | r[4] << 8);
			s_cset = true;
		}
	}
	memset(r, 0, sizeof r);
}

static bool server_keep(int s)
{
	uint8_t r[32];
	bool ok;

	memset(r, 0, sizeof r);
	r[0] = 0xA5;
	memcpy(r + 1, W->srv[s].name, SNAME);
	memcpy(r + 11, W->srv[s].key, 16);
	ok = rec_write(1 + s, r);
	memset(r, 0, sizeof r);
	return ok;
}

static void settings_keep(void)               // the power is not kept: it starts low
{
	uint8_t r[32];

	memset(r, 0, sizeof r);
	r[0] = 0xA6;
	r[1] = s_speed;
	r[2] = s_lead;
	r[3] = (uint8_t)s_cnum;
	r[4] = (uint8_t)(s_cnum >> 8);
	r[5] = s_cset ? 1u : 0u;
	(void)rec_write(AT_SET, r);
}

static void aes_fed(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
	SYSTEM_WatchdogClear();
	AES_Encrypt(key, in, out);
}

static int nth_server(int row)                // the slot of a row of the list, or -1
{
	for (int s = 0; s < SERVERS; s++)
		if (W->srv[s].used && row-- == 0)
			return s;
	return -1;
}
static int servers(void)
{
	int n = 0;

	for (int s = 0; s < SERVERS; s++)
		n += W->srv[s].used;
	return n;
}

// ------------------------------------------------------------------ the modem: 450 baud packets as in app/textcore.c
#define FLAG_SYNC  (1u << 1)
#define FLAG_FULL  (1u << 12)
#define FLAG_DONE  (1u << 13)
#define RX_FLAGS   (FLAG_SYNC | FLAG_FULL | FLAG_DONE)
#define TX_DONE    (1u << 15)
#define MIC_BITS   0x3Fu                      // REG_7D: the mic gain, bits 0..5 on NRFB and 0..4 on NRF (bit 5 is 0 there)
#define R59        0x0008u
#define WORDS      16u
#define WORD_MS    700u                       // no word this long: the packet is over
#define REPLY_MS   250u
#define QUIET_MS   150u
#define GIVE_UP    30000u                     // a message waits this long for a clear channel
#define TRIES      8u
#define OFF_0      (-550)                     // two Minis hear each other with the receiver that far off
#define OFF_MAX    1200
static const int16_t STEP[TRIES] = { 0, -400, 400, -800, 800, -200, 200, -600 };

static void modem_set(bool tx)
{
	BK4819_WriteRegister(BK4819_REG_70, 0x00E0);
	BK4819_WriteRegister(BK4819_REG_72, SPEED[s_speed].r72);
	BK4819_WriteRegister(BK4819_REG_58, SPEED[s_speed].r58);
	BK4819_WriteRegister(BK4819_REG_5A, 0x3072);
	BK4819_WriteRegister(BK4819_REG_5B, 0x576C);
	BK4819_WriteRegister(BK4819_REG_5C, 0x5625);
	BK4819_WriteRegister(BK4819_REG_5D, tx ? 32u << 8 : 34u << 8);
	BK4819_WriteRegister(BK4819_REG_5E, (uint16_t)(64u << 3 | 1u));
}

static void rx_restart(void)
{
	BK4819_WriteRegister(BK4819_REG_59, 0x4000u | R59);
	BK4819_WriteRegister(BK4819_REG_59, R59);
	(void)BK4819_TakeFlags(RX_FLAGS);
	BK4819_WriteRegister(BK4819_REG_59, 0x1000u | R59);
	s_rx_on = false;
	s_rx_n = 0;
}

/* The last requested frequency and the registers after the system applied its trim. */
static uint32_t s_tuned;
static uint16_t s_r38, s_r39;

static void rx_arm(void)
{
	uint32_t f;

	if (!s_cset)                              // no channel picked: the receiver is left alone
		return;
	f = s_cfreq + (uint32_t)(s_offset / 10);

	if (f != s_tuned || BK4819_ReadRegister(BK4819_REG_38) != s_r38 || BK4819_ReadRegister(BK4819_REG_39) != s_r39) {
		BK4819_SetFrequency(f);
		s_tuned = f;
		s_r38 = BK4819_ReadRegister(BK4819_REG_38);
		s_r39 = BK4819_ReadRegister(BK4819_REG_39);
		BK4819_WriteRegister(BK4819_REG_30, 0x0000);
		BK4819_WriteRegister(BK4819_REG_30, 0xBFF1);
	}
	modem_set(false);
	BK4819_WriteRegister(BK4819_REG_3F, (uint16_t)(BK4819_ReadRegister(BK4819_REG_3F) | RX_FLAGS));
	rx_restart();
}

static bool rx_armed(void)                    // RADIO_Apply and the DTMF decoder write these registers
{
	return (BK4819_ReadRegister(BK4819_REG_3F) & RX_FLAGS) == RX_FLAGS && BK4819_ReadRegister(BK4819_REG_58) == SPEED[s_speed].r58;
}

static void modem_off(void)
{
	BK4819_WriteRegister(BK4819_REG_59, 0x4000);
	BK4819_WriteRegister(BK4819_REG_58, 0);
	BK4819_WriteRegister(BK4819_REG_70, 0);
	BK4819_WriteRegister(BK4819_REG_3F, (uint16_t)(BK4819_ReadRegister(BK4819_REG_3F) & ~RX_FLAGS));
	(void)BK4819_TakeFlags(RX_FLAGS);
}

static bool tx_wait(void)
{
	for (unsigned i = 0; i < 100u + s_air_ms * 3u / 10u; i++) {
		SYSTEM_WatchdogClear();
		SYSTEM_DelayMs(5);
		if (BK4819_ReadRegister(BK4819_REG_0C) & 1u) {
			BK4819_WriteRegister(BK4819_REG_02, 0);
			if (BK4819_ReadRegister(BK4819_REG_02) & TX_DONE)
				return true;
		}
	}
	return false;
}

// This radio's noise floor, in RSSI x 64, taken while the app hears nothing and is not sending. 0: not measured yet.
// - A quieter reading pulls it down by a quarter of the gap.
// - Every tick that is not 20 raw (10 dB) above it adds to a clock in wall-clock ms, and the floor rises by 1 raw
//   every FLOOR_RISE_MS, so a low floor always climbs back.
// - Readings 20 raw or more above it are a signal and are left out, unless they last FLOOR_RESEED_MS (20 s) without
//   FLOOR_LOW_MS (1 s) of readings below that line in a row: then the floor is the weakest of them. A stray low reading
//   does not restart the 20 s. That corrects a first reading or a dip that left it too low, and it takes 20 s, so a
//   QSO of a few seconds is never taken for noise. A steady carrier up to FLOOR_MAX + 19 raw is mostly absorbed after
//   those 20 s.
// - The floor never goes above FLOOR_MAX (150 raw, -85 dBm, busy from -75 dBm) on any path: the first reading, the
//   slow rise and the re-seed.
// The floor is meant to sit a little under the mean noise, which the 10 dB margin covers.
#define FLOOR_RISE_MS   3000u
#define FLOOR_RESEED_MS 20000u
#define FLOOR_LOW_MS    1000u
#define FLOOR_MAX       150u
static void floor_learn(void)
{
	uint16_t r = (uint16_t)(BK4819_GetRSSI() * 64u);
	bool over;

	if (!s_floor) {
		s_floor = r > FLOOR_MAX * 64u ? (uint16_t)(FLOOR_MAX * 64u) : r;
		return;
	}
	over = r >= s_floor + BUSY_OVER * 64u;
	if (!over) {
		s_up_ms = (uint16_t)(s_up_ms + APP_TICK_MS);
		if (s_up_ms >= FLOOR_RISE_MS) {
			s_up_ms = (uint16_t)(s_up_ms - FLOOR_RISE_MS);
			if (s_floor + 64u <= FLOOR_MAX * 64u)
				s_floor = (uint16_t)(s_floor + 64u);
		}
		over = r >= s_floor + BUSY_OVER * 64u;
	}
	if (over) {
		s_low_ms = 0;
		if (!s_over_ms || r < s_over_min)
			s_over_min = r;
	} else {
		if (s_low_ms < FLOOR_LOW_MS)
			s_low_ms = (uint16_t)(s_low_ms + APP_TICK_MS);
		if (s_low_ms >= FLOOR_LOW_MS)
			s_over_ms = 0;
		if (r < s_floor)
			s_floor = (uint16_t)(s_floor - (s_floor - r + 3u) / 4u);
	}
	if (over || s_over_ms) {
		s_over_ms = (uint16_t)(s_over_ms + APP_TICK_MS);
		if (s_over_ms >= FLOOR_RESEED_MS) {
			if (s_over_min > FLOOR_MAX * 64u)
				s_over_min = (uint16_t)(FLOOR_MAX * 64u);
			if (s_over_min > s_floor)
				s_floor = s_over_min;
			s_over_ms = 0;
		}
	}
}

// somebody on the channel: the signal's strength above the floor, or the chip's own squelch
static bool carrier(void)
{
	uint16_t lim = (uint16_t)(s_floor / 64u + BUSY_OVER);

	return BK4819_GetRSSI() >= (lim > BUSY_RAW ? lim : BUSY_RAW) || (BK4819_ReadRegister(BK4819_REG_0C) & 2u);
}

static bool channel_clear(void)               // quiet all the while we listen
{
	for (unsigned t = 0; t < LISTEN_MS; t += 10u) {
		if (carrier())
			return false;
		SYSTEM_WatchdogClear();
		SYSTEM_DelayMs(10);
	}
	return true;
}

static const char BUSY[] = "CHANNEL BUSY";

static const char *chan_tx(void)              // 0: on the air, on the channel; else why not (BUSY: later)
{
	const char *why;

	if (!s_onch)
		return "NO CHANNEL PICKED";
	why = RADIO_TxRefusal();
	if (why)
		return why;
	if (!channel_clear())
		return BUSY;
	if (!RADIO_StartTx()) {                   // every transmit check applies
		why = RADIO_TxRefusal();
		return why ? why : "TX REFUSED";
	}
	return 0;
}

// packets one after the other in one transmission; 0: sent, or why not
static const char *transmit(const uint8_t *p, unsigned n)
{
	uint16_t tone, r40, r2b, r7d;
	uint8_t power;
	const char *why = 0;

	modem_off();
	APP_OwnSide();
	tone = gVfo.tx_tone;
	power = gVfo.power;
	gVfo.tx_tone = 0;
	gVfo.power = s_high ? POWER_HIGH : POWER_LOW;
	r7d = BK4819_ReadRegister(BK4819_REG_7D);
	why = chan_tx();                          // every transmit check applies, on the channel
	gVfo.tx_tone = tone;
	gVfo.power = power;
	if (why) {
		rx_arm();
		return why;
	}
	BK4819_WriteRegister(BK4819_REG_7D, (uint16_t)(r7d & ~MIC_BITS));   // the microphone off, on both kinds of radio
	r40 = BK4819_ReadRegister(0x40);
	r2b = BK4819_ReadRegister(0x2B);
	BK4819_WriteRegister(0x40, (uint16_t)((r40 & 0xF000u) | (gVfo.narrow ? 1200u : 1300u)));
	BK4819_WriteRegister(0x2B, 5);
	modem_set(true);
	SYSTEM_DelayMs(30);
	for (unsigned i = 0; i < s_lead_ms; i += 50u) {
		SYSTEM_WatchdogClear();
		SYSTEM_DelayMs(50);
	}
	while (n-- && !why) {
		BK4819_WriteRegister(BK4819_REG_59, 0xC000u | R59);
		BK4819_WriteRegister(BK4819_REG_59, R59);
		BK4819_WriteRegister(BK4819_REG_02, 0);
		BK4819_WriteRegister(BK4819_REG_3F, TX_DONE);
		SYSTEM_DelayMs(20);
		for (unsigned i = 0; i < WORDS; i++, p += 2)
			BK4819_WriteRegister(BK4819_REG_5F, (uint16_t)(p[1] << 8 | p[0]));
		BK4819_WriteRegister(BK4819_REG_59, 0x0800u | R59);
		if (!tx_wait())
			why = "NO ANSWER: THE CHIP";
		BK4819_WriteRegister(BK4819_REG_59, R59);
		BK4819_WriteRegister(BK4819_REG_02, 0);
		SYSTEM_DelayMs(20);
	}
	BK4819_WriteRegister(0x40, r40);
	BK4819_WriteRegister(0x2B, r2b);
	BK4819_WriteRegister(BK4819_REG_3F, 0);
	RADIO_EndTx();
	BK4819_WriteRegister(BK4819_REG_7D, r7d);
	rx_arm();
	s_dirty = true;
	return why;
}

static bool rx_poll(void)                     // a packet is in s_rx
{
	uint16_t f;

	if (RADIO_State() == RADIO_TX)            // a packet comes with a signal: an open squelch (the monitor key) too
		return false;
	if (!rx_armed()) {
		rx_arm();
		return false;
	}
	f = BK4819_TakeFlags(RX_FLAGS);
	if (f & FLAG_SYNC) {
		s_syncs++;
		s_rx_on = true;
		s_rx_n = 0;
		s_rx_ms = WORD_MS;
	}
	if (f & (FLAG_FULL | FLAG_DONE)) {
		unsigned n = f & FLAG_DONE ? WORDS : 1u;
		while (n-- && s_rx_n < WORDS)
			s_rx[s_rx_n++] = BK4819_ReadRegister(BK4819_REG_5F);
		s_rx_on = true;
		s_rx_ms = WORD_MS;
		if (s_rx_n >= WORDS) {
			rx_restart();
			return true;
		}
	}
	if (s_rx_on) {
		if (s_rx_ms <= APP_TICK_MS) {
			s_bad += s_rx_n != 0;
			rx_restart();
		} else
			s_rx_ms = (uint16_t)(s_rx_ms - APP_TICK_MS);
	}
	return false;
}

// ------------------------------------------------------------------ the messages
#define SPREAD   (rnd() % 1500u)              // several may answer: not all at once, and only when it is quiet
#define BACKOFF  (QUIET_MS + SPREAD)          // found somebody there: a new random wait, so that those waiting don't start together
#define OLD      (10u * (s_lead_ms + s_air_ms + 300u))  // time for some six answers, one after the other
#define WAIT     (1700u + LISTEN_MS + REPLY_MS + s_lead_ms + s_air_ms)

static bool here(const Msg_t *m) { return m->srv == s_srv && m->ch == s_ch; }
static bool reading(void) { return s_view == V_CHAT || s_view == V_READ || s_view == V_WRITE; }

static int unread(int srv, int ch)            // ch -1: the whole server
{
	int n = 0;

	for (int i = 0; i < s_n; i++)
		n += W->msg[i].fresh && W->msg[i].srv == srv && (ch < 0 || W->msg[i].ch == ch) && !(reading() && here(&W->msg[i]));
	return n;
}

static Msg_t *nth(int k)                      // the k-th of the open channel
{
	for (int i = 0; i < s_n; i++)
		if (here(&W->msg[i]) && k-- == 0)
			return &W->msg[i];
	return 0;
}
static int count(void)
{
	int n = 0;

	while (nth(n))
		n++;
	return n;
}

static void seen_all(void)                    // the open channel is left
{
	for (int i = 0; i < s_n; i++)
		if (here(&W->msg[i]))
			W->msg[i].fresh = false;
}

// the open channel's, or a server's, are dropped
static void forget(int srv, int ch)
{
	int n = 0;

	for (int i = 0; i < s_n; i++)
		if (W->msg[i].srv != srv || (ch >= 0 && W->msg[i].ch != ch))
			W->msg[n++] = W->msg[i];
	s_n = n;
	s_sel = s_top = 0;
	s_wants = 0;
}

static void add(uint8_t state, uint8_t from, uint8_t id, int srv, int ch, const char *text)
{
	Msg_t *m = &W->msg[0];
	int i;

	for (i = MSGS - 1; i; i--)
		W->msg[i] = W->msg[i - 1];
	if (s_n < MSGS)
		s_n++;
	m->state = state;
	m->from = from;
	m->id = id;
	m->srv = (uint8_t)srv;
	m->ch = (uint8_t)ch;
	m->fresh = state == M_IN;
	for (i = 0; i < FULL && text[i]; i++)
		m->text[i] = text[i] >= 'a' && text[i] <= 'z' ? (char)(text[i] - 32) : text[i];
	m->text[i] = 0;
	if (here(m)) {
		if (s_view == V_READ)                 // the one being read moved down
			s_sel++;
		else
			s_sel = s_top = 0;
	}
	s_dirty = true;
	if (state == M_IN)
		APP_Notify();
	if (state != M_IN)
		return;
	RADIO_Beep(1200, 120);
	event(m->text);
	if (!(reading() && here(m)) && s_view >= V_SERVERS && s_view <= V_WRITE) {
		char *o = Put(W->note, W->srv[srv].name);
		o = PutInt(Put(o, " #"), ch);
		Put(o, ": NEW");
		say(W->note);
	}
}

static void settle(uint8_t state)             // what became of the one on its way
{
	for (int i = 0; i < s_n; i++)
		if (W->msg[i].state == M_SENDING)
			W->msg[i].state = state;
	s_waiting = false;
	s_offset = s_learned;
	if (state == M_FAILED)
		rx_arm();
	s_dirty = true;
	event(state == M_FAILED ? "FAILED" : "DELIVERED");
}

static bool idle(void) { return !s_waiting && !s_re_ms; }

static void seal(const TxtPkt_t *k, int srv, int ch, uint8_t *p)
{
	uint8_t nonce[5];

	for (unsigned i = 0; i < sizeof nonce; i++) {
		nonce[i] = (uint8_t)(rnd() >> 8);
		SYSTEM_DelayUs(37);
	}
	TXA_Seal(AES_Encrypt, &W->keys[srv][ch], nonce, k, p);
	if (AES_Failed())                         // never the text itself
		memset(p, 0x55, TXT_LEN);
}

static void split(TxtPkt_t *k, const char *text, int srv, int ch)
{
	unsigned n = 0, at = 0;

	while (text[n])
		n++;
	s_parts = (uint8_t)((n + TXA_CHARS - 1u) / TXA_CHARS);
	for (unsigned i = 0; i < s_parts; i++) {
		memset(k->text, 0, sizeof k->text);
		k->part = (uint8_t)i;
		k->total = s_parts;
		for (unsigned c = 0; c < TXA_CHARS && at < n; )
			k->text[c++] = text[at++];
		seal(k, srv, ch, W->pkt[i]);
	}
}

// The radios that don't have the app open: a DTMF code, in a transmission of its own with the channel's tone, opens it on their
// main screen (app.c app_code): D, three digits made of the app's name, D. Not if somebody was heard in the last minute.
#define X(h, c) (((h) * 31u + (c)) & 0xFFFFu)
#define CODE    (X(X(X(X(X(X(X(X(0u, 'A'), 'E'), 'S'), ' '), 'T'), 'E'), 'X'), 'T') % 1000u)
static const char *call(void)                 // 0: called, or no need; else why not
{
	static const uint8_t C[5] = { 13, CODE / 100u, CODE / 10u % 10u, CODE % 10u, 13 };
	uint8_t power = gVfo.power;
	uint16_t r7d = BK4819_ReadRegister(BK4819_REG_7D);
	const char *why;

	if (s_near && gAppsUptimeMs - s_near < 60000u)
		return 0;
	Print(9, "CALLING...", COLOR_TX);
	modem_off();
	APP_OwnSide();
	gVfo.power = s_high ? POWER_HIGH : POWER_LOW;
	why = chan_tx();
	gVfo.power = power;
	if (why) {
		rx_arm();
		return why;
	}
	BK4819_WriteRegister(BK4819_REG_7D, (uint16_t)(r7d & ~MIC_BITS));   // the microphone off, on both kinds of radio
	for (unsigned i = 0; i < 20u; i++) {      // half a second first, for their squelch
		SYSTEM_WatchdogClear();
		if (i >= 10u && (i & 1u))
			RADIO_TxToneSilence();
		else if (i >= 10u)
			RADIO_TxTone(C[(i - 10u) / 2u], false);
		SYSTEM_DelayMs(i < 10u ? 50 : 70);
	}
	RADIO_TxToneOff();
	RADIO_EndTx();
	BK4819_WriteRegister(BK4819_REG_7D, r7d);
	SYSTEM_DelayMs(300);                      // for the app to open
	return 0;
}

static void send_now(void)                    // the parts, or the parts again
{
	const char *why = 0;
	int off = s_learned + STEP[s_tries % TRIES];

	if (s_call) {
		why = call();
		s_call = why != 0;
	}
	if (!why) {
		s_offset = (int16_t)(off > OFF_MAX ? OFF_MAX : off < -OFF_MAX ? -OFF_MAX : off);
		Print(9, "SENDING...", COLOR_TX);
		why = transmit(W->pkt[0], s_parts);
	}
	if (why == BUSY) {                        // it waits: not one of its tries
		say(why);
		s_wait_ms = (uint16_t)BACKOFF;
		return;
	}
	if (why) {
		settle(M_FAILED);
		say(why);
		return;
	}
	s_tries++;
	s_busy_ms = 0;
	s_wait_ms = (uint16_t)(WAIT + (rnd() & 0x1FFu) * 4u / 5u);
}

static void send(void)
{
	TxtPkt_t k;
	char full[FULL + 1];

	if (!W->edit[0])
		return;
	if (s_waiting) {
		say("STILL SENDING");
		return;
	}
	Put(Put(Put(full, gRadioName), ":"), W->edit);
	s_heard = 0;
	s_heard_srv = s_srv;
	s_heard_ch = s_ch;
	memset(&k, 0, sizeof k);
	k.from = s_me;
	k.id = ++s_id;
	split(&k, full, s_srv, s_ch);
	add(M_SENDING, s_me, s_id, s_srv, s_ch, full);
	s_waiting = true;
	s_tries = 0;
	s_busy_ms = 0;
	s_call = true;
	send_now();
}

static void unwant(uint8_t from, uint8_t id)
{
	for (int i = 0; i < s_wants; i++)
		if (s_want_from[i] == from && s_want_id[i] == id) {
			s_wants--;
			s_want_from[i] = s_want_from[s_wants];
			s_want_id[i] = s_want_id[s_wants];
		}
}

// somebody says which messages of a channel they have: what we have more, of our newest, is passed on
static void wanted(const TxtPkt_t *k, int srv, int ch)
{
	int n = 0;

	if (k->from == s_me)
		return;
	s_wants = 0;
	s_want_srv = (uint8_t)srv;
	s_want_ch = (uint8_t)ch;
	for (int i = 0; i < s_n && n < ASK; i++) {
		const Msg_t *m = &W->msg[i];
		bool has = m->from == k->from;
		if (m->srv != srv || m->ch != ch)
			continue;
		n++;
		for (unsigned j = 0; j < TXA_BODY; j += 2u)
			has |= (uint8_t)k->text[j] == m->from && (uint8_t)k->text[j + 1u] == m->id;
		if (!has) {
			s_want_from[s_wants] = m->from;
			s_want_id[s_wants++] = m->id;
		}
	}
	s_want_ms = (uint16_t)(400u + rnd() % 2000u);
}

static void pass_on(void)                     // one, the oldest first
{
	TxtPkt_t k;
	uint8_t from = s_want_from[s_wants - 1], id = s_want_id[s_wants - 1];

	for (int i = 0; i < s_n; i++) {
		const Msg_t *m = &W->msg[i];
		if (m->from == from && m->id == id && m->srv == s_want_srv && m->ch == s_want_ch) {
			memset(&k, 0, sizeof k);
			k.from = from;
			k.id = id;
			k.relay = true;
			split(&k, m->text, m->srv, m->ch);
			if (transmit(W->pkt[0], s_parts) == BUSY) {
				s_want_ms = (uint16_t)BACKOFF;
				return;                       // later
			}
			break;
		}
	}
	unwant(from, id);
	s_want_ms = (uint16_t)(600u + s_lead_ms + rnd() % 600u);
}

static void sync(void)                        // asks the others of the channel for what we miss
{
	TxtPkt_t k;
	const Msg_t *m;

	if (!idle()) {
		say("STILL SENDING");
		return;
	}
	memset(&k, 0, sizeof k);
	k.from = s_me;
	k.id = ++s_id;
	k.kind = TXK_SYNC;
	for (int i = 0; i < ASK && (m = nth(i)) != 0; i++) {
		k.text[2 * i] = (char)m->from;
		k.text[2 * i + 1] = (char)m->id;
	}
	seal(&k, s_srv, s_ch, W->pkt[0]);
	const char *why = transmit(W->pkt[0], 1);
	say(why ? why : "ASKED");
}

static void answered(const TxtPkt_t *k)
{
	int n;

	for (n = 0; n < s_heard; n++)
		if (s_heard_by[n] == k->from)
			return;
	if (!n)
		s_learned = s_offset;
	if (n < (int)sizeof s_heard_by)
		s_heard_by[s_heard++] = k->from;
	for (n = 0; n < (int)NAME_LEN && k->text[n] >= ' ' && k->text[n] <= '~'; n++)
		s_heard_name[n] = k->text[n];
	s_heard_name[n] = 0;
	s_wait_ms = (uint16_t)WAIT;               // the others may still answer
	s_dirty = true;
}

static void got(const TxtPkt_t *k, int srv, int ch)
{
	char b[TXA_PARTS * TXA_CHARS + 1u];
	unsigned i, n = 0;

	if (!k->total) {
		if (k->kind == TXK_SYNC)
			wanted(k, srv, ch);
		else if (s_waiting && k->to == s_me && k->re == s_id && srv == s_heard_srv && ch == s_heard_ch)
			answered(k);
		return;
	}
	if (k->from == s_me)                      // our own, off the air again
		return;
	if (k->relay && srv == s_want_srv && ch == s_want_ch)      // another one passes it on: we need not
		unwant(k->from, k->id);
	for (i = 0; i < SEEN; i++)
		if (s_seen[i].id == k->id && s_seen[i].from == k->from && s_seen[i].srv == srv && s_seen[i].ch == ch)
			goto answer;
	if (k->from != s_in_from || k->id != s_in_id || k->total != s_in_total || srv != s_in_srv || ch != s_in_ch) {
		s_in_from = k->from;
		s_in_id = k->id;
		s_in_total = k->total;
		s_in_srv = (uint8_t)srv;
		s_in_ch = (uint8_t)ch;
		s_in_have = 0;
	}
	memcpy(W->in[k->part], k->text, TXA_CHARS + 1u);
	s_in_have |= (uint8_t)(1u << k->part);
	if (s_in_have != (1u << k->total) - 1u)
		return;
	for (i = 0; i < k->total; i++)
		for (const char *s = W->in[i]; *s; )
			b[n++] = *s++;
	b[n] = 0;
	s_in_total = 0;
	s_seen[s_seen_at].from = k->from;
	s_seen[s_seen_at].id = k->id;
	s_seen[s_seen_at].srv = (uint8_t)srv;
	s_seen[s_seen_at].ch = (uint8_t)ch;
	s_seen_at = (uint8_t)((s_seen_at + 1u) % SEEN);
	add(M_IN, k->from, k->id, srv, ch, b);
answer:
	if (k->relay)
		return;
	s_re_to = k->from;
	s_re_id = k->id;
	s_re_srv = (uint8_t)srv;
	s_re_ch = (uint8_t)ch;
	s_re_ms = (uint16_t)(REPLY_MS + SPREAD + (s_air_ms + 50u) * (k->total - 1u - k->part));
	s_re_old = 0;
	s_hold = 0;
}

static void packet(void)                      // whose is it?
{
	TxtPkt_t k;

	for (int s = 0; s < SERVERS; s++)
		for (int c = 0; W->srv[s].used && c < CHANS; c++) {
			SYSTEM_WatchdogClear();
			if (TXA_Open(AES_Encrypt, &W->keys[s][c], (const uint8_t *)s_rx, &k)) {
				s_good++;
				s_near = gAppsUptimeMs;
				got(&k, s, c);
				s_dirty = true;
				return;
			}
		}
	s_bad++;
	s_dirty = true;
}

static void reply(void)
{
	TxtPkt_t k;

	memset(&k, 0, sizeof k);
	k.from = s_me;
	k.id = s_re_id;
	k.to = s_re_to;
	k.re = s_re_id;
	Put(k.text, gRadioName);
	// W->pkt holds the message on its way: the answer is made in the receive buffer, which is free now
	seal(&k, s_re_srv, s_re_ch, (uint8_t *)s_rx);
	if (transmit((const uint8_t *)s_rx, 1) == BUSY)
		s_re_ms = (uint16_t)BACKOFF;                  // later, while it is not too old
}

static void run(void)
{
	if (!s_cset)                              // nothing before the channel is picked
		return;
	if (rx_poll())
		packet();
	if (s_waiting && carrier()) {
		s_busy_ms = (uint16_t)(s_busy_ms + APP_TICK_MS);
		if (s_busy_ms >= GIVE_UP) {
			settle(M_FAILED);
			say(BUSY);
		}
	}
	if (s_say && gAppsUptimeMs - s_say_at > 2500u) {
		s_say = 0;
		s_dirty = true;
	}
	if (RADIO_State() == RADIO_TX || s_rx_on)
		return;
	floor_learn();
	if (s_re_ms) {
		s_re_old = (uint16_t)(s_re_old + APP_TICK_MS);
		if (s_re_ms > APP_TICK_MS)
			s_re_ms = (uint16_t)(s_re_ms - APP_TICK_MS);
		else if (carrier() && s_hold < HOLD_MS) {
			s_hold = (uint16_t)(s_hold + QUIET_MS);
			s_re_ms = QUIET_MS;
		}
		else {
			s_re_ms = 0;
			if (s_re_old < OLD)
				reply();
		}
		return;
	}
	if (!s_waiting) {
		if (s_wants) {
			if (s_want_ms > APP_TICK_MS)
				s_want_ms = (uint16_t)(s_want_ms - APP_TICK_MS);
			else if (carrier())
				s_want_ms = (uint16_t)BACKOFF;
			else
				pass_on();
		}
		return;
	}
	if (s_wait_ms > APP_TICK_MS)
		s_wait_ms = (uint16_t)(s_wait_ms - APP_TICK_MS);
	else if (s_heard)
		settle(M_DELIVERED);
	else if (s_tries >= TRIES) {
		settle(M_FAILED);
		say("NO ANSWER");
	} else if (carrier())
		s_wait_ms = (uint16_t)BACKOFF;        // not the moment it clears: everyone waiting would
	else
		send_now();
}

// ------------------------------------------------------------------ keys
static void go(uint8_t view)
{
	s_view = view;
	s_dirty = s_full = true;
}

static void apply(void)
{
	s_air_ms = (uint16_t)(70u + 416000u / SPEED[s_speed].baud);      // 52 bytes
	s_lead_ms = LEAD[s_lead];
}

static void type(uint8_t view, char *buf, int max, TextKind_t kind)
{
	TEXT_Start(&s_te, buf, (uint8_t)max, kind);
	go(view);
}

static void ask_password(void)
{
	if (servers() == SERVERS) {
		say("SIX ARE ALL IT HAS");
		return;
	}
	memset(W->edit, 0, sizeof W->edit);
	type(V_PASS, W->edit, TXA_PHRASE, TEXT_FREE);
}

// a server of the password typed, in the first free place; its name is asked next
static void join(void)
{
	Server_t *v;
	int s = 0, i;

	Print(8, "MAKING THE KEY...", COLOR_WARN);
	while (W->srv[s].used)
		s++;
	v = &W->srv[s];
	TXA_Master(aes_fed, W->edit, TXA_ROUNDS, v->key);
	memset(W->edit, 0, sizeof W->edit);
	if (AES_Failed())
		return;
	for (i = 0; i < SERVERS; i++)
		if (i != s && W->srv[i].used && same(W->srv[i].key, v->key, 16)) {
			memset(v, 0, sizeof *v);
			go(V_SERVERS);
			say("YOU ARE IN IT");
			return;
		}
	PutInt(Put(v->name, "SERVER "), s + 1);
	s_srv = (uint8_t)s;
	Put(W->edit, v->name);
	type(V_SNAME, W->edit, SNAME, TEXT_NAME);
}

static void joined(bool named)
{
	Server_t *v = &W->srv[s_srv];

	if (named && W->edit[0]) {
		memset(v->name, 0, sizeof v->name);
		Put(v->name, W->edit);
	}
	v->used = true;
	rooms_of(s_srv);
	s_row = 0;
	for (int i = 0; i < s_srv; i++)
		s_row = (uint8_t)(s_row + W->srv[i].used);
	if (!server_keep(s_srv))
		say("NOT KEPT: THE FLASH");
	s_ch = 0;
	go(V_CHANS);
}

static void leave_server(void)
{
	uint8_t r[32];

	if (s_waiting && s_heard_srv == s_srv)
		settle(M_FAILED);
	if (s_re_srv == s_srv)
		s_re_ms = 0;
	forget(s_srv, -1);
	memset(&W->srv[s_srv], 0, sizeof W->srv[0]);
	memset(W->keys[s_srv], 0, sizeof W->keys[0]);
	s_in_total = 0;
	memset(r, 0xFF, sizeof r);
	if (gAppsFlashOk)
		(void)STORE_Put(REC(1 + s_srv), r);   // gone from the flash too
	s_row = 0;
	go(V_SERVERS);
}

static void open_chan(int c)
{
	s_ch = (uint8_t)c;
	s_sel = s_top = 0;
	go(V_CHAT);
}

static void next_unread(void)                 // the newest one's channel
{
	for (int i = 0; i < s_n; i++)
		if (W->msg[i].fresh && !here(&W->msg[i])) {
			seen_all();
			s_srv = W->msg[i].srv;
			open_chan(W->msg[i].ch);
			return;
		}
	say("NOTHING NEW");
}

static void set_next(void)
{
	if (s_set == S_SPEED)
		s_speed = (uint8_t)((s_speed + 1u) % SPEEDS);
	else if (s_set == S_POWER)
		s_high = !s_high;
	else if (s_set == S_LEAD)
		s_lead = (s_lead + 1u) & 3u;
	else if (s_set == S_CHAN) {
		pick_start();
		go(V_PICK);
	} else {
		Put(W->edit, gRadioName);
		type(V_NAME, W->edit, NAME_LEN, TEXT_NAME);
	}
	apply();
}

static int wrap(int v, int by, int n) { return (v + n + by) % n; }

static void begin_run(void)                   // the channel is there: listening, and the servers
{
	chan_enter();
	rx_arm();
	go(V_SERVERS);
	if (!servers())
		ask_password();
}

static void pick_keep(void)                   // MENU on the picking screen
{
	bool first = !s_cset;

	s_cnum = (uint16_t)s_pick;
	s_cfreq = s_pick_f;
	s_cset = true;
	settings_keep();
	if (first)
		begin_run();
	else {
		s_offset = s_learned = OFF_0;
		s_re_ms = 0;                          // nothing meant for the old channel goes out on the new one
		s_wants = 0;
		chan_enter();
		go(V_SET);
		rx_arm();
	}
}

static void typed(TextResult_t r)             // a field is done
{
	bool ok = r == TEXT_DONE;

	TEXT_End();
	switch (s_view) {
	case V_PASS:
		if (ok && W->edit[7])                 // 8 and more
			join();
		else if (ok)
			type(V_PASS, W->edit, TXA_PHRASE, TEXT_FREE);
		else
			go(V_SERVERS);
		break;
	case V_SNAME:
		joined(ok);
		break;
	case V_NAME:
		if (ok && NAME_Set(W->edit))
			say("NOT KEPT");
		go(V_SET);
		break;
	default:
		go(V_CHAT);
		if (ok)
			send();
	}
}

static AppsResult_t key(KEY_Code_t k)
{
	int by = k == KEY_ACT_UP ? -1 : k == KEY_ACT_DOWN ? 1 : 0, digit = KEY_Digit(k), n;
	bool menu = k == KEY_ACT_MENU, back = k == KEY_ACT_EXIT;

	s_dirty = true;
	if (s_view == V_WRITE || s_view == V_PASS || s_view == V_SNAME || s_view == V_NAME) {
		TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);
		if (r != TEXT_EDITING)
			typed(r);
		return APPS_STAY;
	}
	if (s_view == V_PICK) {
		if (by)                               // UP the one before, DOWN the next
			pick_step(by);
		else if (menu && s_pick >= 0)
			pick_keep();
		else if (back) {
			if (!s_cset)                      // the first time there is no way past it
				return APPS_EXIT;
			go(V_SET);                        // changing it: the old one stays
		}
		return APPS_STAY;
	}
	if (s_view <= V_WARN) {
		if (back)
			return APPS_EXIT;
		if (k == KEY_STAR && s_view == V_WARN) {
			servers_load();
			apply();
			APP_OwnSide();
			s_me = (uint8_t)(1u + rnd() % 255u);
			s_id = (uint8_t)rnd();
			s_offset = s_learned = OFF_0;
			if (s_cset)
				begin_run();
			else {                            // first use: a channel from the memory, before anything else
				pick_start();
				go(V_PICK);
			}
		}
		return APPS_STAY;
	}
	if (s_view == V_SET) {
		if (back) {
			settings_keep();
			go(s_back);
			rx_arm();
		} else if (by)
			s_set = (uint8_t)wrap(s_set, by, SETS);
		else if (menu)
			set_next();
		return APPS_STAY;
	}
	if (s_view == V_LEAVE) {
		if (menu)
			leave_server();
		else if (back)
			go(V_SERVERS);
		return APPS_STAY;
	}
	if (s_view != V_READ && s_view != V_CHANS && k == KEY_3) {
		if (!idle())                          // the speed stays while one is on its way
			say("STILL SENDING");
		else {
			s_back = s_view;
			s_set = 0;
			go(V_SET);
		}
		return APPS_STAY;
	}
	if (k == KEY_STAR) {
		next_unread();
		return APPS_STAY;
	}
	switch (s_view) {
	case V_SERVERS:
		n = servers();
		if (back)
			return APPS_EXIT;
		if (by)
			s_row = (uint8_t)wrap(s_row, by, n + 1);
		else if (menu && s_row == n)
			ask_password();
		else if ((menu || digit == 0) && s_row < n) {
			s_srv = (uint8_t)nth_server(s_row);
			s_ch = 0;
			go(menu ? V_CHANS : V_LEAVE);
		}
		break;
	case V_CHANS:
		if (back)
			go(V_SERVERS);
		else if (by)
			s_ch = (uint8_t)wrap(s_ch, by, CHANS);
		else if (digit >= 0)
			open_chan(digit);
		else if (menu)
			open_chan(s_ch);
		break;
	case V_READ:
	case V_CHAT:
		n = count();
		if (back) {
			if (s_view == V_READ)
				go(V_CHAT);
			else if (s_waiting && s_heard_srv == s_srv && s_heard_ch == s_ch) {      // stops sending it
				settle(M_FAILED);
				say("STOPPED");
			} else {
				seen_all();
				go(V_CHANS);
			}
		} else if (by && s_sel + by >= 0 && s_sel + by < n) {
			s_sel += by;
			s_full = s_view == V_READ;
		} else if (menu && n && s_view == V_CHAT)
			go(V_READ);
		else if (digit == 1 || (menu && !n)) {
			memset(W->edit, 0, sizeof W->edit);
			type(V_WRITE, W->edit, TYPED, TEXT_FREE);
		} else if (digit == 4)
			sync();
		else if (digit == 0 && s_view == V_CHAT && idle())
			forget(s_srv, s_ch);
		break;
	default:
		break;
	}
	return APPS_STAY;
}

// ------------------------------------------------------------------ the screen
static char *spaces(char *o, const char *b, int to)
{
	while (o - b < to)
		*o++ = ' ';
	*o = 0;
	return o;
}

static void lines(int r, const char *s, int rows, uint16_t color)
{
	char b[22];

	while (rows--) {
		int k = 0;
		while (k < 21 && *s)
			b[k++] = *s++;
		b[k] = 0;
		Print(r++, b, color);
	}
}

static void bottom(const char *hint)
{
	Print(9, s_say ? s_say : hint, s_say ? COLOR_WARN : COLOR_DIM);
}

static void counts(void)
{
	char b[40], *o = PutInt(Put(b, "SYNC "), s_syncs % 10000);

	o = PutInt(Put(o, " OK "), s_good % 10000);
	PutInt(Put(o, " BAD "), s_bad % 10000);
	Print(8, b, COLOR_DIM);
}

static void draw_servers(void)
{
	int n = servers();

	for (int i = 0; i < 8; i++) {
		char b[32], *o = b;
		uint16_t color = COLOR_TEXT;
		int s = nth_server(i);
		b[0] = 0;
		if (s >= 0) {
			int u = unread(s, -1);
			o = Put(Put(b, i == s_row ? "> " : "  "), W->srv[s].name);
			if (u) {
				o = PutInt(Put(spaces(o, b, 14), "("), u);
				Put(o, ")");
				color = COLOR_WARN;
			}
		} else if (i == n)
			Put(b, i == s_row ? "> + JOIN A SERVER" : "  + JOIN A SERVER");
		Print(i, b, i == s_row ? COLOR_ACCENT : i == n ? COLOR_INFO : color);
	}
	counts();
	bottom(s_row < n ? "MENU OPEN 3SET 0LEAVE" : "MENU JOIN  3 SET");
}

static void draw_chans(void)
{
	for (int c = 0; c < CHANS; c++) {
		char b[16], *o = PutInt(Put(b, c == s_ch ? ">#" : " #"), c);
		int u = unread(s_srv, c);
		if (u) {
			o = PutInt(Put(o, " ("), u);
			o = Put(o, ")");
		}
		UI_PrintPadded(b, (uint8_t)(c < 5 ? 2 : 66), (uint8_t)(16 + 11 * (c % 5)), c == s_ch ? COLOR_ACCENT : u ? COLOR_WARN : COLOR_TEXT, COLOR_BG, 10);
	}
	counts();
	bottom("MENU OR ITS DIGIT");
}

static uint16_t color_of(const Msg_t *m)
{
	return m->state == M_IN ? (m->fresh ? COLOR_WARN : COLOR_TEXT) : m->state == M_DELIVERED ? COLOR_RX : m->state == M_FAILED ? COLOR_TX : COLOR_INFO;
}

static void draw_chat(void)
{
	static const char MARK[] = { '<', '>', '=', '!' };
	char b[48], *o;

	if (s_sel < s_top)
		s_top = s_sel;
	if (s_sel >= s_top + SHOWN)
		s_top = s_sel - SHOWN + 1;
	for (int i = 0; i < SHOWN; i++) {
		const Msg_t *m = nth(s_top + i);
		bool sel = s_top + i == s_sel;
		unsigned at = 0;
		for (int row = 0; row < 2; row++) {   // as it is, over two rows
			int k = 0;
			if (m && !row) {
				b[k++] = MARK[m->state];
				b[k++] = sel ? '*' : ' ';
			}
			while (m && m->text[at] && k < 21)
				b[k++] = m->text[at++];
			b[k] = 0;
			Print(2 * i + row, !m && !i && !row ? "NO MESSAGES YET" : b, m ? sel ? COLOR_ACCENT : color_of(m) : COLOR_DIM);
		}
	}
	if (s_heard && s_heard_srv == s_srv && s_heard_ch == s_ch) {
		Put(Put(PutInt(b, s_heard), " GOT IT: "), s_heard_name);
		Print(8, b, COLOR_RX);
	} else
		counts();
	if (s_waiting) {
		o = PutInt(Put(b, "TRY "), s_tries);
		Put(o, "  EXIT STOPS");
		bottom(b);
	} else
		bottom("1 WRITE 3 SET 4 SYNC");
}

static void set_row(uint8_t r, const char *name, const char *value)
{
	char b[32];

	Put(Put(Put(b, r == s_set ? "> " : "  "), name), value);
	Print(1 + r, b, r == s_set ? COLOR_ACCENT : COLOR_TEXT);
}

static void draw_pick(void)
{
	char b[24];

	Print(0, "PICK THE CHANNEL", COLOR_INFO);
	Print(1, "ALL TEXT USES IT", COLOR_TEXT);
	Print(2, "NEVER THE VFO", COLOR_TEXT);
	if (s_pick >= 0) {
		PutInt(Put(b, "MEMORY "), s_pick);
		Print(4, b, COLOR_ACCENT);
		APPS_FormatMhz(b, s_pick_f);
		Print(5, b, COLOR_ACCENT);
	} else {
		Print(4, "NO MEMORY CHANNEL IN", COLOR_WARN);
		Print(5, "VHF OR UHF", COLOR_WARN);
	}
	Channel_t c;
	if (s_pick >= 0 && CHANNEL_Load((uint16_t)s_pick, &c)) {
		if (!c.tx)
			Print(6, "RECEIVE ONLY: NO TX", COLOR_WARN);
		else if (c.tx != c.rx) {
			APPS_FormatMhz(Put(b, "TX "), c.tx);
			Print(6, b, COLOR_ACCENT);
		}
	}
	Print(8, s_cset ? "EXIT: KEEP THE OLD" : "EXIT LEAVES THE APP", COLOR_DIM);
	bottom("UP DN PICK  MENU OK");
}

static void draw_set(void)
{
	char b[16], v[24], *o;

	Put(PutInt(b, SPEED[s_speed].baud), " BAUD");
	set_row(S_SPEED, "SPEED ", b);
	set_row(S_POWER, "POWER ", s_high ? "HIGH" : "LOW");
	Put(PutInt(b, LEAD[s_lead]), " MS");
	set_row(S_LEAD, "CARRIER ", b);
	o = Put(PutInt(v, s_cnum), " ");
	APPS_FormatMhz(o, s_cfreq);
	set_row(S_CHAN, "CH ", v);
	set_row(S_NAME, "NAME ", gRadioName);
	Print(7, s_high ? "DUMMY LOAD ONLY" : "", COLOR_TX);
	bottom("MENU CHANGE");
}

static void draw_field(void)
{
	char c[FULL + 2];

	TEXT_Line(&s_te, c, s_te.max);
	Print(0, s_view == V_PASS ? "PASSWORD, 8 TO 16" : s_view == V_SNAME ? "WHAT YOU CALL IT" : s_view == V_NAME ? "THE RADIO'S NAME" : "", COLOR_INFO);
	lines(2, c, 4, COLOR_WARN);
	Print(7, TEXT_ModeName(&s_te), COLOR_DIM);
	bottom(s_view == V_WRITE ? "MENU SEND * DEL F 123" : "MENU OK  * DEL  F 123");
}

static void draw(void)
{
	char t[24], f[12];

	APPS_FormatMhz(f, s_cfreq);
	if (s_view == V_CHANS || s_view == V_CHAT || s_view == V_READ || s_view == V_WRITE || s_view == V_LEAVE) {
		char *o = Put(t, W->srv[s_srv].name);
		if (s_view != V_CHANS && s_view != V_LEAVE)
			PutInt(Put(o, " #"), s_ch);
	} else
		Put(t, s_view == V_SERVERS ? "SERVERS" : "AES TEXT");
	if (s_full)
		Clear(t, s_view == V_SERVERS ? f : "");
	s_full = false;
	switch (s_view) {
	case V_BROKEN:
		Print(1, "THE CHIPS AES BLOCK", COLOR_TX);
		Print(2, "IS WRONG. NOT SENDING", COLOR_TX);
		break;
	case V_WARN:
		Print(0, "RESEARCH ONLY", COLOR_TX);
		Print(2, "DUMMY LOAD ONLY", COLOR_WARN);
		Print(9, "* IT IS ON", COLOR_DIM);
		break;
	case V_SERVERS: draw_servers(); break;
	case V_CHANS:   draw_chans(); break;
	case V_CHAT:    draw_chat(); break;
	case V_SET:     draw_set(); break;
	case V_PICK:    draw_pick(); break;
	case V_LEAVE:
		Print(1, "LEAVE THIS SERVER?", COLOR_WARN);
		Print(3, "ITS KEY IS WIPED", COLOR_TEXT);
		Print(9, "MENU YES  EXIT NO", COLOR_DIM);
		break;
	case V_READ: {
		const Msg_t *m = nth(s_sel);
		if (m)
			lines(1, m->text, 4, COLOR_TEXT);
		bottom("1 ANSWER   EXIT BACK");
		break;
	}
	default:        draw_field();
	}
}

static AppsResult_t tick(bool full)
{
	s_full |= full;
	if (s_view > V_WARN) {
		if (AES_Failed()) {
			modem_off();
			chan_leave();
			TEXT_End();
			go(V_BROKEN);
		} else
			run();
	}
	if (s_dirty || s_full) {
		s_dirty = false;
		draw();
	}
	return APPS_STAY;
}

static void enter(void)
{
	uint32_t len;

	W = (Work_t *)(void *)SCRATCH_Get(&len);
	memset(W, 0, sizeof *W);
	s_speed = 2;
	s_floor = s_up_ms = s_over_ms = s_low_ms = s_hold = 0;
	s_cset = false;
	s_onch = s_call = false;
	s_cfreq = 0;
	s_pick = -1;
	go(AES_Test() ? V_WARN : V_BROKEN);
}

static void leave(void)
{
	TEXT_End();
	if (s_view > V_WARN) {
		modem_off();
		RADIO_Apply();
	}
	chan_leave();
	if (W)                                    // the keys too
		memset(W, 0, sizeof *W);
}

USER_APP_RX("AES TEXT", enter, key, tick, leave, "DUMMY LOAD ONLY\n1  WRITE\n3  SETTINGS\n4  GET MISSED\n*  NEXT UNREAD\n0  CLEAR CHAT\n0  LEAVE SERVER\nMENU  OPEN CHANNEL\nUP/DN  PICK\n0-9  A CHANNEL\nEXIT  BACK/LEAVE");
