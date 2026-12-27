// PAGER: POCSAG (512, 1200, 2400 bits/s) and FLEX (1600, 3200, 6400 bits/s), receive only.
//
// Two ways in. The receive-audio wire (PC6, pin 34; the system's sampler, WIRE_Start) gives every rate and both protocols. Without
// it, the radio chip's own FSK modem can receive POCSAG at 512, 1200 or 2400: its packet mode, sync word set to POCSAG's and 64
// bytes read after it (one batch), as the firmware's TEXT app uses the same modem. FLEX and the 2/4-level rates still need the wire. The chip
// path is experimental: its register values are the ones the firmware's TEXT app uses for the same modem; tried on a radio, but no
// POCSAG page heard yet.
//
// On the radio:  MENU listens on the side's frequency (again: stops)     UP / DOWN tune (stopped: pages)
//                1 both, 2 POCSAG only, 3 FLEX only                     4 / 6 older, newer page
//                7 the chip modem's rate: 512, 1200, 2400              # clears the pages
//                EXIT stops, or leaves
// Or set MODULATION to POCSAG or FLEX and the main screen reads the pages on its frequency, saying each one in a line at the
// bottom (APP_ModeSay), as other radios show who talks.
#include "app/userapp.h"
extern "C" {                                             // the chip's header has no C++ guards of its own
#include "driver/bk4819.h"
#include "driver/system.h"
#include "driver/wire.h"
}
#include "pager-decoder.hpp"

#define APP_VERSION "0.5"
#define APP_MODES "POCSAG,FLEX"                          // MODULATION offers both (system 1.0.16): gAppModeIdx says which
#define APP_NEEDS "APP_ModeSay,gAppModeIdx,APP_Background"   // 1.0.12, and the mode and the big run slot (1.0.16, 1.0.18)

extern "C" {
void *malloc(size_t n);
void free(void *p);
}

#define CHIP_FLAGS  (BK4819_INT_FSK_SYNC | BK4819_INT_FSK_FULL | BK4819_INT_FSK_RX_DONE)
#define CHIP_CLEAR  0x4008u                              // REG_59: clear the receive FIFO, 32-bit sync word
#define CHIP_RX     0x1008u                              // REG_59: receive on, 32-bit sync word
#define CHIP_INV    0x0400u                              // REG_59: the data turned round

static Pager   *s_pager;
static bool     s_on, s_run, s_vmode, s_wire, s_chip, s_no_path;
static uint32_t s_freq, s_next, s_seen, s_vm_ms, s_regs_ms, s_last_ms;
static uint8_t  s_mode;                                  // 0 both, 1 POCSAG, 2 FLEX
static uint8_t  s_row, s_sel;
static uint16_t s_keep2b, s_keep43, s_keep47, s_keep48;

// the chip's FSK modem: POCSAG's sync word, 64 bytes after it (16 codewords), no CRC of the chip's own
static const uint16_t CHIP_RATE[3] = { 512, 1200, 2400 };
static const uint16_t CHIP_R72[3] = { 5286, 12389, 24779 };   // baud x 10.32444, as the chip's tone/rate word
static const uint16_t CHIP_R58[3] = { 0x00C1, 0x00C1, 0x00C9 };   // plain FSK; the wider filter for 2400
static const uint16_t CHIP_TAIL[3] = { 1500, 700, 450 };      // ms with no word: the packet is over
static uint8_t  s_chip_rate = 1;                          // 1200
static uint16_t s_chip_inv;                               // REG_59's invert bit
static uint16_t s_chip_w[32];
static uint8_t  s_chip_n, s_chip_got;
static uint32_t s_chip_ms, s_chip_arm_ms, s_chip_syncs;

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

// ---- the receiver, held by the app ----
static void listen(uint32_t f)
{
	if (!s_on) {
		RADIO_ProbeBegin();
		s_keep2b = BK4819_ReadRegister(0x2B);
		s_keep43 = BK4819_ReadRegister(0x43);
		s_keep47 = BK4819_ReadRegister(0x47);
		s_keep48 = BK4819_ReadRegister(0x48);
	}
	s_on = true;
	s_freq = f;
	RADIO_ProbeListen(f);                                // s_listen stays true: the receive priority must not retune the chip
	BK4819_WriteRegister(0x47, 0x6140);                  // AF FM at the chip's output
	BK4819_WriteRegister(0x2B, (uint16_t)(s_keep2b | 0x0700u));   // the receive filters off: the pages' square waves stay
	BK4819_WriteRegister(0x43, 0x4048);                  // 12.5 kHz
	BK4819_WriteRegister(0x48, 0xB00F);                  // the AF DAC at zero: the speaker is quiet
}

static void quiet(void)
{
	if (!s_on)
		return;
	BK4819_WriteRegister(0x2B, s_keep2b);
	BK4819_WriteRegister(0x43, s_keep43);
	BK4819_WriteRegister(0x47, s_keep47);
	BK4819_WriteRegister(0x48, s_keep48);
	RADIO_ProbeEnd();
	s_on = false;
}

static void tap(const int16_t *x, uint32_t n)            // in the wire's interrupt
{
	if (s_pager)
		s_pager->feed(x, n);
}

// ---- the chip's own FSK modem: POCSAG without the wire ----
static bool chip_armed(void)
{
	return (BK4819_ReadRegister(0x3F) & CHIP_FLAGS) == CHIP_FLAGS && (BK4819_ReadRegister(0x58) & 1u);
}

static void chip_arm(void)                               // after a batch, or when the radio took the chip back
{
	BK4819_WriteRegister(0x70, 0x00E0);                  // tone 2 on, its gain 96: the FSK path's
	BK4819_WriteRegister(0x72, CHIP_R72[s_chip_rate]);
	BK4819_WriteRegister(0x58, CHIP_R58[s_chip_rate]);    // plain FSK, receive, on
	BK4819_WriteRegister(0x5A, 0x7CD2);                  // POCSAG's sync word 0x7CD215D8
	BK4819_WriteRegister(0x5B, 0x15D8);
	BK4819_WriteRegister(0x5C, 0x5625);                  // no CRC of the chip's
	BK4819_WriteRegister(0x5D, 64u << 8);                // 64 bytes: the 16 codewords of a batch
	BK4819_WriteRegister(0x5E, 64u << 3 | 4u);
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) | CHIP_FLAGS));
	(void)BK4819_TakeFlags(CHIP_FLAGS);
	BK4819_WriteRegister(0x59, (uint16_t)(CHIP_CLEAR | s_chip_inv));
	BK4819_WriteRegister(0x59, (uint16_t)(CHIP_RX | s_chip_inv));
	s_chip = true;
	s_chip_n = 0;
	s_chip_got = 0;
	s_chip_ms = s_chip_arm_ms = ms();
}

static void chip_off(void)
{
	if (!s_chip)
		return;
	BK4819_WriteRegister(0x59, 0x4000);
	BK4819_WriteRegister(0x58, 0);
	BK4819_WriteRegister(0x70, 0);
	BK4819_WriteRegister(0x3F, (uint16_t)(BK4819_ReadRegister(0x3F) & ~CHIP_FLAGS));
	(void)BK4819_TakeFlags(CHIP_FLAGS);
	s_chip = false;
}

static void chip_batch(void)
{
	uint8_t b[64];

	for (unsigned i = 0; i < s_chip_n; i++) {            // the FIFO's low byte came first
		b[2u * i] = (uint8_t)s_chip_w[i];
		b[2u * i + 1u] = (uint8_t)(s_chip_w[i] >> 8);
	}
	s_pager->modem_batch(b, s_chip_n * 2u, s_chip_rate, (s_chip_inv & CHIP_INV) != 0);
	s_chip_n = 0;
}

static void chip_poll(void)
{
	uint32_t now;
	uint16_t f;
	uint8_t n;

	if (!s_chip || !s_pager)
		return;
	now = ms();
	if (!chip_armed()) {                                 // RADIO_Apply or another app wrote them
		chip_arm();
		return;
	}
	f = BK4819_TakeFlags(CHIP_FLAGS);
	if (f & BK4819_INT_FSK_SYNC) {
		s_chip_syncs++;
		s_chip_got = 1;
		s_chip_n = 0;
		s_chip_ms = now;
	}
	if (f & (BK4819_INT_FSK_FULL | BK4819_INT_FSK_RX_DONE)) {
		n = (f & BK4819_INT_FSK_RX_DONE) ? 32u : 4u;
		while (n-- && s_chip_n < 32u)
			s_chip_w[s_chip_n++] = BK4819_ReadRegister(0x5F);
		s_chip_ms = now;
	}
	if (s_chip_n >= 32u) {
		chip_batch();
		chip_arm();
	} else if (s_chip_got && now - s_chip_ms > CHIP_TAIL[s_chip_rate]) {
		if (s_chip_n >= 16u)
			chip_batch();
		chip_arm();
	} else if (!s_chip_got && now - s_chip_arm_ms > 3000u) {
		s_chip_inv ^= CHIP_INV;                          // no sync: try the other polarity
		chip_arm();
	}
}

static void age(void)                                    // the chip's modem makes no samples: keep the pages' clock going
{
	uint32_t now = ms(), d = now - s_last_ms;

	s_last_ms = now;
	if (!s_wire && s_pager && d)
		s_pager->advance(d * 24u);
}

// ---- listening ----
static void stop(void)
{
	if (!s_run)
		return;
	chip_off();
	if (s_wire) {
		WIRE_Stop();
		s_wire = false;
	}
	quiet();
	s_run = false;
}

static void start(uint32_t f)
{
	stop();
	if (!s_pager)
		return;
	s_pager->init();
	listen(f);
	s_wire = s_mode == 1u ? false : WIRE_Start(tap);    // POCSAG alone can use the chip's modem alone
	if (s_mode == 2u && !s_wire) {                       // FLEX has no path without the wire
		quiet();
		s_no_path = true;
		s_row = 0;
		s_next = 0;
		return;
	}
	s_no_path = false;
	if (s_mode != 2u)
		chip_arm();
	s_seen = 0;
	s_next = 0;
	s_last_ms = ms();
	s_regs_ms = ms();
	s_row = 0;
	s_run = true;
}

// ---- as a mode of the main screen (MODULATION: POCSAG or FLEX) ----
// The system enters the app with gAppMode set and leaves it at once; the app goes on in the background: the wire's samples and the
// chip's modem through the decoder, each page said in a line on the main screen. Ended (tick(false)) when another app opens or the
// side, its mode or frequency changes; the radio's own settings back with RADIO_Apply.
static void vm_regs(void)                                // the receive filters off, 12.5 kHz, the chip's own sound down; again after the radio
{
	uint16_t r = BK4819_ReadRegister(0x2B);

	if ((r & 0x0700u) != 0x0700u)
		BK4819_WriteRegister(0x2B, (uint16_t)(r | 0x0700u));
	if (BK4819_ReadRegister(0x43) != 0x4048u)
		BK4819_WriteRegister(0x43, 0x4048);
	BK4819_WriteRegister(0x47, 0x6140);
	if (BK4819_ReadRegister(0x48) != 0xB00Fu)
		BK4819_WriteRegister(0x48, 0xB00F);
}

static void vm_end(void)
{
	if (!s_vmode)
		return;
	chip_off();
	WIRE_Stop();
	quiet();
	free(s_pager);
	s_pager = 0;
	RADIO_Apply();
	s_vmode = false;
	s_wire = false;
}

static bool want(uint8_t proto)                          // the mode's protocol (1: POCSAG, 2: FLEX)
{
	return s_mode == 0u || (s_mode == 1u && proto == PAGER_POCSAG) || (s_mode == 2u && proto == PAGER_FLEX);
}

static const char *kind_name(uint8_t kind)
{
	return kind == PAGER_NUM ? "NUM" : kind == PAGER_TONE ? "TONE" : "ALPHA";
}

static void vm_say(const PagerPage *pg)                  // 21 characters at most
{
	char b[24], *o = b;
	unsigned i = 0;

	o = Put(o, pg->proto == PAGER_FLEX ? "FLX " : "POC ");
	o = PutInt(o, (int)pg->cap);
	if (pg->text[0]) {
		*o++ = ' ';
		while (i < 8u && pg->text[i] && o < b + 21)
			*o++ = pg->text[i++];
	}
	*o = 0;
	APP_ModeSay(b, pg->text[0] ? COLOR_INFO : COLOR_WARN);
}

static void vm_tick(bool run)
{
	if (!run) {
		vm_end();
		return;
	}
	if (!s_pager)
		return;
	age();
	if (s_wire)
		s_pager->poll(s_mode != 2u, s_mode != 1u, 256u);
	chip_poll();
	if (s_pager->seq != s_seen) {
		const PagerPage *pg = &s_pager->page[0];
		s_seen = s_pager->seq;
		if (want(pg->proto))
			vm_say(pg);
	}
	if (ms() - s_vm_ms >= 250u) {
		s_vm_ms = ms();
		vm_regs();
	}
}

static void vm_start(void)
{
	s_pager = (Pager *)malloc(sizeof(Pager));
	if (!s_pager)
		return;
	s_pager->init();
	s_mode = gAppModeIdx ? 2u : 1u;
	s_seen = 0;
	s_chip_syncs = 0;
	s_chip_inv = 0;
	s_last_ms = ms();
	s_regs_ms = ms();
	listen(APP_Vfo()->freq);
	vm_regs();
	s_wire = s_mode == 1u ? false : WIRE_Start(tap);
	if (s_mode == 1u)
		chip_arm();
	if (!s_wire && s_mode == 2u) {                       // FLEX has no path without the wire
		chip_off();
		free(s_pager);
		s_pager = 0;
		APP_ModeSay("FLEX NEEDS THE WIRE", COLOR_WARN);
		RADIO_Apply();
		return;
	}
	s_vmode = true;
	s_vm_ms = ms();
}

// ---- the screen ----
static char *fq(char *o, uint32_t f)                     // 454.93750 -> "454.93750"
{
	uint32_t r = f % 100000u, d = 10000u;

	o = PutInt(o, (int)(f / 100000u));
	*o++ = '.';
	for (; d; d /= 10u)
		*o++ = (char)('0' + r / d % 10u);
	*o = 0;
	return o;
}

static void draw_row(void)
{
	char b[40];
	uint16_t color = COLOR_TEXT;
	const PagerPage *pg = 0;
	unsigned np = s_pager ? s_pager->pages() : 0;
	uint32_t age_s = 0;

	if (s_pager && np) {
		if (s_sel >= np)
			s_sel = (uint8_t)(np - 1u);
		pg = &s_pager->page[s_sel];
		{
			uint32_t now = s_pager->samples / 24u;
			age_s = now > pg->at ? (now - pg->at) / 1000u : 0;
		}
	}
	b[0] = 0;
	switch (s_row) {
	case 0: {
		char *o = fq(b, s_run ? s_freq : APP_Vfo()->freq);
		o = Put(o, s_run ? " RX" : " ST");
		if (s_mode == 1u)
			Put(o, " POC");
		else if (s_mode == 2u)
			Put(o, " FLX");
		color = s_run ? COLOR_RX : COLOR_DIM;
		break;
	}
	case 1:
		if (pg) {
			PutInt(Put(b, "CAP "), (int)pg->cap);
			color = COLOR_TEXT;
		} else if (s_no_path && s_mode == 2u) {
			Put(b, "FLEX NEEDS THE WIRE");
			color = COLOR_WARN;
		} else {
			Put(b, s_run ? "WAITING FOR PAGES" : "MENU: LISTEN");
			color = s_run ? COLOR_DIM : COLOR_INFO;
		}
		break;
	case 2:
		if (pg) {
			char *o = Put(b, pg->proto == PAGER_FLEX ? "FLEX " : "POCSAG ");
			o = PutInt(o, pg->rate);
			o = Put(o, " ");
			if (pg->func != 0xFF) {
				o = Put(o, "F");
				o = PutInt(o, pg->func);
				o = Put(o, " ");
			}
			Put(o, kind_name(pg->kind));
			color = pg->kind == PAGER_TONE ? COLOR_WARN : COLOR_INFO;
		} else {
			char *o = PutInt(Put(b, "SYNC "), s_pager ? (int)s_pager->syncs : 0);
			PutInt(Put(o, "  BAD "), s_pager ? (int)s_pager->bad : 0);
			color = COLOR_DIM;
		}
		break;
	case 3: case 4: case 5:
		if (pg) {
			unsigned at = (unsigned)(s_row - 3u) * 21u, i = 0;
			for (unsigned n = 0; pg->text[n] && i < 21u; n++)
				if (n >= at)
					b[i++] = pg->text[n];
			b[i] = 0;
			color = COLOR_TEXT;
		}
		break;
	case 6:
		if (pg) {
			char *o = PutInt(Put(b, "PAGE "), s_sel + 1);
			o = PutInt(Put(o, " OF "), (int)np);
			if (age_s < 3600u) {
				o = Put(o, "  ");
				o = PutInt(o, (int)age_s);
				Put(o, "S");
			}
			color = COLOR_DIM;
		}
		break;
	case 7:
		if (s_pager) {
			char *o = PutInt(Put(b, "PAGES "), (int)np);
			o = PutInt(Put(o, "  WIRE "), (int)s_pager->syncs);
			(void)o;
		}
		color = COLOR_DIM;
		break;
	case 8: {
		char *o = PutInt(Put(b, "CHIP "), CHIP_RATE[s_chip_rate]);
		if (s_chip)
			PutInt(Put(o, "  SYNC "), (int)s_chip_syncs);
		else
			Put(o, "  OFF");
		color = s_chip ? COLOR_DIM : COLOR_INFO;
		break;
	}
	default:
		Put(b, s_run ? "MENU STOP  # CLEAR" : "MENU RX  UP DN TUNE");
		color = COLOR_DIM;
		break;
	}
	b[21] = 0;
	Print(s_row, b, color);
	s_row++;
}

static AppsResult_t tick(bool full)
{
	if (full) {
		Clear("PAGER", "RX ONLY");
		s_row = 0;
	}
	if (s_run && s_pager && !s_vmode) {
		age();
		if (s_wire)
			s_pager->poll(s_mode != 2u, s_mode != 1u, 256u);
		chip_poll();
		if (ms() - s_regs_ms >= 250u) {
			s_regs_ms = ms();
			BK4819_WriteRegister(0x2B, (uint16_t)(s_keep2b | 0x0700u));
			BK4819_WriteRegister(0x43, 0x4048);
			BK4819_WriteRegister(0x47, 0x6140);
			BK4819_WriteRegister(0x48, 0xB00F);
		}
		if (s_pager->seq != s_seen) {
			const PagerPage *pg = &s_pager->page[0];
			s_seen = s_pager->seq;
			s_sel = 0;
			if (want(pg->proto))
				RADIO_Beep(1500, 30);
		}
	}
	if (s_row >= 10u) {
		if (ms() - s_next < 400u)
			return APPS_STAY;
		s_next = ms();
		s_row = 0;
	}
	draw_row();
	return APPS_STAY;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (k == KEY_ACT_EXIT) {
		if (s_run)
			stop();
		else
			return APPS_EXIT;
		return APPS_STAY;
	}
	if (k == KEY_ACT_MENU) {
		if (s_run)
			stop();
		else
			start(APP_Vfo()->freq);
		s_sel = 0;
	} else if (k == KEY_ACT_UP || k == KEY_ACT_DOWN) {
		if (s_run) {
			int d = k == KEY_ACT_UP ? 1 : -1;
			stop();
			APP_Step(d);
			start(APP_Vfo()->freq);
		} else if (s_pager) {
			unsigned np = s_pager->pages();
			if (k == KEY_ACT_UP && s_sel)
				s_sel--;
			else if (k == KEY_ACT_DOWN && s_sel + 1u < np)
				s_sel++;
		}
	} else if (k == KEY_4 || k == KEY_6) {
		if (s_pager) {
			unsigned np = s_pager->pages();
			if (k == KEY_4 && s_sel + 1u < np)
				s_sel++;
			else if (k == KEY_6 && s_sel)
				s_sel--;
		}
	} else if (k == KEY_1 || k == KEY_2 || k == KEY_3) {
		uint8_t m = k == KEY_1 ? 0u : k == KEY_2 ? 1u : 2u;
		if (m != s_mode) {
			s_mode = m;
			if (m != 2u)
				s_no_path = false;
			if (s_run && m == 2u && !s_wire) {           // FLEX has no path without the wire
				stop();
				if (s_pager) {
					s_pager->init();
					s_seen = 0;
				}
				s_no_path = true;
			} else if (s_run && m == 2u) {
				chip_off();                          // FLEX is the wire's
			} else if (s_run && m != 2u && !s_chip) {
				chip_arm();
			}
		}
	} else if (k == KEY_7) {
		s_chip_rate = (uint8_t)((s_chip_rate + 1u) % 3u);
		if (s_chip)
			chip_arm();
	} else if (k == KEY_HASH) {
		if (s_pager) {
			s_pager->clear();
			s_seen = 0;
			s_sel = 0;
		}
	}
	s_row = 0;
	return APPS_STAY;
}

static void enter(void)
{
	s_pager = 0;
	s_on = s_run = s_vmode = s_wire = s_chip = s_no_path = false;
	s_mode = s_sel = 0;
	s_seen = 0;
	s_row = 0;
	s_next = 0;
	s_vm_ms = 0;
	s_regs_ms = 0;
	s_last_ms = ms();
	s_chip_n = s_chip_got = 0;
	s_chip_inv = 0;
	s_chip_syncs = 0;
	if (gAppMode) {                                      // as the main screen's mode
		vm_start();
		return;
	}
	APP_HoldSaves(true);
	APP_OwnSide();
	s_pager = (Pager *)malloc(sizeof(Pager));
	if (s_pager)
		s_pager->init();
}

static void leave(void)
{
	if (s_vmode) {
		if (!APP_Background(vm_tick))
			vm_end();
		return;
	}
	stop();
	free(s_pager);
	s_pager = 0;
	APP_HoldSaves(false);
}

USER_APP_RX("PAGER", enter, key, tick, leave,
            "POCSAG AND FLEX\nMENU  LISTEN/STOP\nUP/DN  TUNE/PAGE\n4 6  PAGE\n1  BOTH\n2  POCSAG\n3  FLEX\n7  CHIP RATE\n#  CLEAR\nEXIT  STOP/LEAVE\nFLEX NEEDS THE WIRE");
