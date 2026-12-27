// MPT 1327 (Open-UV5R-Mini app): an MPT 1327 trunked system's control channel, through the BK4819's own FSK modem, no wire.
// Tune the main screen to the control channel, open the app, MENU listens. A first look: whether the modem gets the bits,
// and which way round (mptdec.h). Receive only.
//
// The modem: FFSK 1200/1800 Hz, the SYNC 0xC4D7 as its 16-bit sync word (found in either polarity), then a packet of LEN
// bytes, read out of its FIFO 4 words at a time (as the system's APRS receive does it, radio/fskrx.c).
//
// By cable (the remote monitor, "!app ..."): r: each packet as "@m <way> <hex>" from then on; n <bytes>: the packet length;
// s: the counts.
#include "app/userapp.h"
#include "app/monitor.h"
#include "driver/bk4819.h"
#include "driver/system.h"
#include "radio/radio.h"
#include "mptdec.h"

#define APP_VERSION "0.2"

#define FULL_WORDS 4u
#define TAIL_MS    300u
#define MAXW       64u

static bool     s_on, s_raw;
static uint32_t s_freq;
static uint16_t s_keep43, s_keep48;
static uint8_t  s_len = 30;                         // bytes after the SYNC
static uint16_t s_w[MAXW];
static uint8_t  s_nw;
static bool     s_in;
static uint32_t s_t;
static uint32_t s_syncs, s_packets, s_good;
static uint32_t s_hits[MPT_WAYS];
static uint64_t s_last[4];                          // the last codewords found
static uint8_t  s_last_way;
static uint16_t s_sys;                              // the last data codeword's 15 bits after its first: SYS if it is a CCSC
static uint8_t  s_redraw;

static void arm(void)
{
	BK4819_WriteRegister(0x70, 0x80E0);
	BK4819_WriteRegister(0x71, 18584);              // 1800 Hz (x 10.32444)
	BK4819_WriteRegister(0x72, 12389);              // 1200 Hz
	BK4819_WriteRegister(0x58, (uint16_t)(1u << 13 | 7u << 10 | 3u << 8 | 3u << 6 | 1u << 1 | 1u));   // FFSK 1200/1800, RX gain 3, on
	BK4819_WriteRegister(0x5A, MPT_SYNC);
	BK4819_WriteRegister(0x5B, MPT_SYNC);
	BK4819_WriteRegister(0x5C, 0xAA30);             // no CRC of its own
	BK4819_WriteRegister(0x5D, (uint16_t)((s_len - 1u) << 8));
	BK4819_WriteRegister(0x5E, (uint16_t)(64u << 3 | FULL_WORDS));
	BK4819_WriteRegister(0x59, 0x4000);             // FIFOs cleared
	BK4819_WriteRegister(0x59, 0x1000);             // receive on, 16-bit sync word
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) | BK4819_INT_FSK_RX));
	BK4819_TakeFlags(BK4819_INT_FSK_RX);
	s_in = false;
	s_nw = 0;
	s_t = SYSTEM_Ms();
}

static bool armed(void)
{
	return (BK4819_ReadRegister(0x3F) & BK4819_INT_FSK_RX) == BK4819_INT_FSK_RX && (BK4819_ReadRegister(0x58) & 1u);
}

static void start(void)
{
	s_freq = gVfo.freq;
	RADIO_ProbeBegin();
	s_keep43 = BK4819_ReadRegister(0x43);
	s_keep48 = BK4819_ReadRegister(0x48);
	RADIO_ProbeListen(s_freq);
	BK4819_WriteRegister(0x43, 0x4048);             // 12.5 kHz
	BK4819_WriteRegister(0x48, 0xB3B0);             // its sound down: the data's tones aren't for listening to
	s_on = true;
	arm();
}

static void stop(void)
{
	if (!s_on)
		return;
	BK4819_WriteRegister(0x59, 0x4000);
	BK4819_WriteRegister(0x58, 0);
	BK4819_WriteRegister(0x70, 0);
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) & ~BK4819_INT_FSK_RX));
	BK4819_TakeFlags(BK4819_INT_FSK_RX);
	BK4819_WriteRegister(0x43, s_keep43);
	BK4819_WriteRegister(0x48, s_keep48);
	RADIO_ProbeEnd();
	s_on = false;
}

static char *hex(char *o, uint64_t v, unsigned digits)
{
	static const char H[] = "0123456789ABCDEF";

	for (unsigned i = digits; i--; )
		*o++ = H[v >> (4u * i) & 15u];
	*o = 0;
	return o;
}

static void packet(void)
{
	MptGot_t g;
	char b[160], *o;

	s_packets++;
	if (s_raw) {
		o = Put(b, "@m ");
		for (unsigned i = 0; i < s_nw && o < b + sizeof b - 6; i++)
			o = hex(o, s_w[i], 4);
		MON_Line(b);
	}
	if (!MPT_Scan(s_w, s_nw, &g, s_hits))
		return;
	s_good += g.n;
	s_last_way = g.way;
	for (unsigned i = 0; i < g.n; i++) {
		for (unsigned k = 3; k; k--)
			s_last[k] = s_last[k - 1u];
		s_last[0] = g.cw[i];
		if (!(g.cw[i] >> 63))
			s_sys = (uint16_t)(g.cw[i] >> 48 & 0x7FFFu);
		if (s_raw) {
			o = PutInt(Put(b, "@c way "), g.way);
			o = PutInt(Put(o, " at "), g.at[i]);
			hex(Put(o, " "), g.cw[i], 16);
			MON_Line(b);
		}
	}
	s_redraw = 1;
}

static void poll(void)
{
	uint16_t f;

	if (!armed()) {                                  // the system took the chip back (RADIO_Apply, the DTMF decoder)
		arm();
		return;
	}
	f = BK4819_TakeFlags(BK4819_INT_FSK_RX);
	if (f & BK4819_INT_FSK_SYNC) {
		s_syncs++;
		s_in = true;
		s_nw = 0;
		s_t = SYSTEM_Ms();
	}
	if (f & BK4819_INT_FSK_FULL) {
		s_t = SYSTEM_Ms();
		for (unsigned i = 0; i < FULL_WORDS; i++) {
			uint16_t w = BK4819_ReadRegister(0x5F);
			if (s_nw < MAXW)
				s_w[s_nw++] = w;
		}
	}
	if ((f & BK4819_INT_FSK_RX_DONE) || (s_in && SYSTEM_Ms() - s_t > TAIL_MS)) {
		while (s_nw < (s_len + 1u) / 2u)
			s_w[s_nw++] = BK4819_ReadRegister(0x5F);   // the rest still in the FIFO
		packet();
		arm();
	}
}

static bool command(const char *c)
{
	char b[160], *o;

	switch (*c) {
	case 'r':
		s_raw = !s_raw;
		MON_Line(s_raw ? "@r 1" : "@r 0");
		return true;
	case 'n': {
		int v = 0;
		for (c++; *c == ' '; c++)
			;
		while (*c >= '0' && *c <= '9')
			v = v * 10 + (*c++ - '0');
		if (v < 4 || v > 120)
			return false;
		s_len = (uint8_t)v;
		if (s_on)
			arm();
		PutInt(Put(b, "@n "), v);
		MON_Line(b);
		return true;
	}
	case 's':
		o = PutInt(Put(b, "@s syncs "), (int)s_syncs);
		o = PutInt(Put(o, " packets "), (int)s_packets);
		o = PutInt(Put(o, " good "), (int)s_good);
		o = Put(o, " ways");
		for (unsigned i = 0; i < MPT_WAYS; i++)
			o = PutInt(Put(o, " "), (int)s_hits[i]);
		MON_Line(b);
		return true;
	}
	return false;
}

static void draw(bool full)
{
	char b[24], *o;

	if (full)
		Clear("MPT 1327", "RX ONLY");
	o = PutInt(Put(b, "FREQ "), (int)(s_freq / 100000u));
	o = Put(o, ".");
	{
		uint32_t r = s_freq % 100000u;
		char d[6];
		for (int i = 4; i >= 0; i--) {
			d[i] = (char)('0' + r % 10u);
			r /= 10u;
		}
		d[5] = 0;
		Put(o, d);
	}
	Print(0, s_on ? b : "MENU: LISTEN HERE", s_on ? COLOR_TEXT : COLOR_DIM);
	o = PutInt(Put(b, "SYNC "), (int)s_syncs);
	PutInt(Put(o, " PKT "), (int)s_packets);
	Print(1, b, COLOR_TEXT);
	o = PutInt(Put(b, "CODEWORDS "), (int)s_good);
	if (s_good)
		PutInt(Put(o, " WAY "), s_last_way);
	Print(2, b, s_good ? COLOR_RX : COLOR_DIM);
	o = Put(b, "SYS ");
	if (s_good)
		hex(o, s_sys, 4);
	else
		Put(o, "-");
	Print(3, b, COLOR_INFO);
	for (unsigned i = 0; i < 4u; i++) {              // the 48 bits of information, A address / D data
		if (!s_last[i]) {
			Print(4 + (int)i, "", COLOR_DIM);
			continue;
		}
		o = Put(b, s_last[i] >> 63 ? "A " : "D ");
		hex(o, s_last[i] >> 16, 12);
		Print(4 + (int)i, b, i ? COLOR_DIM : COLOR_TEXT);
	}
	Print(9, s_on ? "MENU STOP  EXIT LEAVE" : "MENU LISTEN EXIT LEAVE", COLOR_DIM);
}

static void enter(void)
{
	s_on = s_raw = false;
	s_syncs = s_packets = s_good = 0;
	for (unsigned i = 0; i < MPT_WAYS; i++)
		s_hits[i] = 0;
	for (unsigned i = 0; i < 4u; i++)
		s_last[i] = 0;
	s_sys = 0;
	s_freq = gVfo.freq;
	gMonApp = command;
}

static void leave(void)
{
	stop();
	gMonApp = 0;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_EXIT)
		return APPS_EXIT;
	if (k == KEY_MENU) {
		if (s_on)
			stop();
		else
			start();
		draw(true);
	}
	return APPS_STAY;
}

static AppsResult_t tick(bool full)
{
	static uint16_t ms;

	if (s_on)
		poll();
	if (full || s_redraw || (ms = (uint16_t)(ms + APP_TICK_MS)) >= 500u) {
		draw(full);
		s_redraw = 0;
		ms = 0;
	}
	return APPS_STAY;
}

USER_APP_RX("MPT 1327", enter, key, tick, leave,
            "TUNE TO ITS CONTROL\nCHANNEL FIRST\nMENU  LISTEN/STOP\nNO WIRE NEEDED\nTHE CHIP'S MODEM\nEXIT  LEAVE");
