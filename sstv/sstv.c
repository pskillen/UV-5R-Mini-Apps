// SSTV: Robot 36 and PD120 pictures (the ISS on 437.550 or 145.800 MHz) through the receive-audio wire (docs/RX-WIRE.md of the firmware), on the display and over Bluetooth LE
// to a phone (docs/). It only receives: nothing here can key the transmitter.
//
// The wire's 24 kHz samples come through the IO feature into a ring and go through sstv_core.c; sstv_link.c makes frames and the
// display's rows, sstv_ble.c sends them. The ring is emptied first in every tick; the display gets one row of the picture or one line
// of text a tick, and a picture row that finds the last one still waiting is left out. A sample never is.
//
// Keys: V/M steps through ISS on 437.550, ISS on 145.800, VFO and TYP (once one was typed). UP/DOWN tune 2.5 kHz up or down from
// there, for the Doppler shift; a picture under way goes on. Six digits type a frequency in kHz; EXIT while typing drops it. MENU switches the BK4819's receive filters between as they were (STD) and off (FLAT), as in TNC WIRE. # switches what the
// phone gets, 128 or 320 points a row; a picture under way ends there. A/B shows how the app keeps up. * clears,
// with the A/B line only the counters.
// The display stays lit while the app is open.
//
// Built with the App builder from sstv.app.txt (mkapp.py) against the system's sources.
#include <stddef.h>
#include "app/userapp.h"
#include "board.h"
#include "bt/bt.h"
#include "driver/bk4819.h"
#include "sstv_ble.h"
#include "sstv_link.h"

#define APP_VERSION "1.2"
#define APP_NEEDS "BT_Raw"           // the rest of what the site shows is in manifest.json

#define RING     4096u               // 170 ms of the wire's samples
#define EMPTY    (-32768)            // a slot already read: the wire gives (reading - 512) * 16, never this
#define CHUNK    64u
#define F_ISS_U  43755000u           // 10 Hz units
#define F_ISS_V  14580000u
#define OFF_STEP 250                 // tuning, 10 Hz units: 2.5 kHz
#define OFF_MAX  1500                // 437.550 MHz from the ISS is up to 10 kHz off
#define F_MIN    13000000u           // what can be typed
#define F_MAX    52000000u
#define KEEP_KEY 0x53533031u         // "SS01": the layout of Keep_t
#define TOP      11u                 // the picture on the display: under the title
#define TEXT_Y   111u                // and two lines of text below it, 9 rows apart

enum { SRC_ISS_V, SRC_VFO, SRC_TYPED, SRC_ISS_U, SRC_N };   // saved: the first three are 0.7's
static const char *const SRC_NAME[SRC_N] = { " ISS", " VFO", " TYP", " ISS" };
static const uint8_t SRC_NEXT[SRC_N] = { SRC_VFO, SRC_TYPED, SRC_ISS_U, SRC_ISS_V };

typedef struct {                     // what the app keeps between openings
	uint8_t  src, flat, format;
	uint32_t typed;                  // 10 Hz units, 0: none yet
} Keep_t;

typedef struct {
	int16_t    ring[RING];
	Sstv_t     rx;
	SstvLink_t link;
	uint8_t    row[2u * SSTV_RGB_W];     // a picture row for the display
	char       shown[2][22];
	uint16_t   shown_c[2];
	uint8_t    colours[SSTV_KEEP_C]; // of the kept picture; the last member: without the room for it the app does without
} Mem_t;
_Static_assert(SSTV_KEEP_Y <= BLE_KEEP, "the kept picture's brightness is in Bluetooth's RAM");

static Mem_t *s_m;
static const IoFeature_t *s_io;
static const StorageFeature_t *s_st;
static const InputFeature_t *s_in;
static const LightFeature_t *s_light;
static Keep_t   s_keep;
static bool     s_dirty;             // s_keep is not saved yet (a save is refused within 5 s of the last)
static uint32_t s_freq, s_rd;        // s_freq: without s_off
static int32_t  s_off;               // tuned away from it, 10 Hz units; not saved
static uint16_t s_keep2b;
static bool     s_claimed, s_stream, s_listen, s_diag;
static const char *s_why, *s_note;
static char     s_entry[7];
static uint8_t  s_entry_n;
static bool     s_keeps;             // there is room to keep a picture
static bool     s_row, s_wipe;       // a picture row waits; the picture's place is to be cleared
static uint8_t  s_row_y;
static uint32_t s_t, s_status_t, s_start_t, s_cpu_t;
// how it keeps up: the ring found full, picture rows left out, the longest time between drains, drain and drawing (ms), the decoder's
// share of the processor in percent
static uint32_t s_ovr, s_left, s_gap, s_work, s_draw, s_busy;
static uint8_t  s_cpu;
static uint32_t s_got, s_rate, s_low;   // the wire's samples: in this second, a second, and the fewest (0: none yet). Interrupts held
                                         // too long lose samples before the ring, where s_ovr does not see it
// Bluetooth takes 1 to 2 % of the samples with a link and about 0.3 % while it only advertises, now more, now less, and the rows wave.
// The clock says how many should have come:
// s_lag of them are behind, s_least at the least (the wire comes in blocks), s_due is the clock's remainder. More than that are made up.
static int32_t  s_lag, s_least;
static uint32_t s_due;
static int16_t  s_held;                  // the last sample
static bool     s_filling;

static uint32_t ms_of(uint32_t raw) { return (uint32_t)((uint64_t)raw * 1000u / SYSTEM_TicksPerSec()); }

/* ------------------------------------------------------------------ what the decoder gives */
void SSTV_Out(uint8_t type, const uint8_t *frame, unsigned n)
{
	if (type == SSTV_T_START)
		s_start_t = SYSTEM_Ms();
	BLE_Frame(type, frame, n);
}

void SSTV_OutRow(uint16_t row, const uint8_t *p)
{
	if (!row)
		s_wipe = true;
	if (s_row) {
		s_left++;
		return;
	}
	memcpy(s_m->row, p, sizeof s_m->row);
	s_row_y = (uint8_t)(TOP + row);
	s_row = true;
}

static void decoder(uint8_t id)      // from the start, in the format chosen
{
	SSTV_Init(&s_m->rx, s_keep.format == SSTV_F_PACK ? SSTV_PD_W : SSTV_RGB_W);
	SSTV_LinkInit(&s_m->link, s_keep.format, id);
}

static void keep(void)               // at 128 points a picture is kept and sent from there
{
	bool on = s_keeps && s_keep.format == SSTV_F_RGB565;
	uint8_t *y = BLE_Deep(!on);

	SSTV_Stop(&s_m->rx);                 // after that: its END goes into the new queue
	SSTV_LinkKeep(y, on ? s_m->colours : 0);
}

/* ------------------------------------------------------------------ the receiver */
static bool typable(uint32_t f) { return f >= F_MIN && f <= F_MAX; }

static void filters(void)            // REG_2B bits 10, 9, 8: receive high-pass, low-pass, de-emphasis off
{
	BK4819_WriteRegister(0x2B, s_keep.flat ? (uint16_t)(s_keep2b | 0x0700u) : s_keep2b);
}

static void listen_at(void)
{
	RADIO_ProbeListen((uint32_t)((int32_t)s_freq + s_off));
	filters();                           // it may have set REG_2B
}

static void step(int32_t by)         // the decoder is left alone: it bridges the few ms without a signal
{
	s_note = 0;
	if (s_off + by > OFF_MAX || s_off + by < -OFF_MAX)
		return;
	s_off += by;
	listen_at();
}

static void tune(void)
{
	s_note = 0;
	s_off = 0;
	s_freq = s_keep.src == SRC_VFO ? gVfo.freq : s_keep.src == SRC_TYPED ? s_keep.typed : s_keep.src == SRC_ISS_V ? F_ISS_V : F_ISS_U;
	if (!s_listen)
		return;
	SSTV_Stop(&s_m->rx);
	decoder(s_m->link.id);
	listen_at();
}

static void save(void)
{
	s_dirty = s_st && s_st->save(KEEP_KEY, &s_keep, sizeof s_keep) != sizeof s_keep;
}

static void digit(int d)             // the sixth makes a frequency in kHz
{
	uint32_t khz = 0;

	s_entry[s_entry_n++] = (char)('0' + d);
	s_entry[s_entry_n] = 0;
	s_note = 0;
	if (s_entry_n < 6u)
		return;
	for (unsigned i = 0; i < 6u; i++)
		khz = khz * 10u + (uint32_t)(s_entry[i] - '0');
	s_entry_n = 0;
	if (!typable(khz * 100u)) {
		s_note = "130-520 MHZ ONLY";
		return;
	}
	s_keep.typed = khz * 100u;
	s_keep.src = SRC_TYPED;
	tune();
	save();
}

/* ------------------------------------------------------------------ opening and leaving */
static void enter(void)
{
	const IoFeature_t *io = (const IoFeature_t *)SYS_Feature(SYS_FEATURE_IO, IO_FEATURE_REV);
	const StorageFeature_t *st = (const StorageFeature_t *)SYS_Feature(SYS_FEATURE_STORE, APPDATA_FEATURE_REV);
	const InputFeature_t *in = (const InputFeature_t *)SYS_Feature(SYS_FEATURE_INPUT, INPUT_FEATURE_REV);
	const LightFeature_t *light = (const LightFeature_t *)SYS_Feature(SYS_FEATURE_LIGHT, 1);   // backlight() is in the first revision
	const uint16_t need = (uint16_t)(offsetof(IoFeature_t, analog_stop) + sizeof(io->analog_stop));

	uint32_t size = sizeof *s_m;

	s_claimed = s_stream = s_listen = s_diag = s_dirty = s_row = false;
	s_why = s_note = 0;
	s_entry_n = s_cpu = 0;
	s_rd = s_ovr = s_left = s_gap = s_work = s_draw = s_busy = s_got = s_rate = s_low = 0;
	s_filling = false;
	s_held = 0;
	s_light = light && light->size >= offsetof(LightFeature_t, backlight) + sizeof(light->backlight) ? light : 0;
	s_wipe = true;
	s_st = st && st->size >= sizeof(StorageFeature_t) ? st : 0;
	if (!s_st || s_st->load(KEEP_KEY, &s_keep, sizeof s_keep) != sizeof s_keep || s_keep.src >= SRC_N || s_keep.format > SSTV_F_PACK
	    || (s_keep.typed && !typable(s_keep.typed)) || (s_keep.src == SRC_TYPED && !s_keep.typed)) {
		memset(&s_keep, 0, sizeof s_keep);
		s_keep.src = SRC_ISS_U;
	}
	if (s_keep.format == SSTV_F_PD)      // 320 points, saved by 1.1 or older
		s_keep.format = SSTV_F_PACK;
	s_io = io && io->size >= need ? io : 0;
	s_in = in && in->size >= sizeof(InputFeature_t) && in->claim(INPUT_BIT(KEY_HASH)) ? in : 0;
	s_m = (Mem_t *)malloc(size);
	s_keeps = s_m != 0;
	if (!s_m) {
		size = offsetof(Mem_t, colours);
		s_m = (Mem_t *)malloc(size);
	}
	if (!s_io || !s_m) {
		s_why = s_m ? "NO IO FEATURE" : "NO MEMORY";
		return;
	}
	memset(s_m, 0, size);
	for (unsigned i = 0; i < RING; i++)
		s_m->ring[i] = EMPTY;
	decoder((uint8_t)SYSTEM_Raw());      // an id the phone has not just seen: it would go on with that picture
	(void)BLE_Start();                   // before the samples run: it takes a while. Without it the display still works
	keep();

	RADIO_ProbeBegin();
	s_keep2b = BK4819_ReadRegister(0x2B);
	s_listen = true;
	tune();
	s_claimed = s_io->pin_claim(PIN_WIRE, IO_MODE_IN);
	s_stream = s_claimed && s_io->analog_stream(PIN_WIRE, WIRE_RATE, s_m->ring, RING);
	if (!s_stream)
		s_why = "WIRE BUSY";
	s_t = s_cpu_t = SYSTEM_Raw();
}

static void leave(void)
{
	if (s_dirty)
		save();
	if (s_io) {
		s_io->analog_stop();
		if (s_claimed)
			s_io->pin_release(PIN_WIRE);
	}
	if (s_listen) {
		BK4819_WriteRegister(0x2B, s_keep2b);
		RADIO_ProbeEnd();
	}
	if (s_in)
		s_in->release(INPUT_BIT(KEY_HASH));
	free(s_m);                           // before Bluetooth goes: it may be from Bluetooth's heap
	s_m = 0;
	BLE_Stop();
	s_io = 0;
	s_st = 0;
	s_in = 0;
	s_light = 0;                         // the system puts the backlight back
	s_claimed = s_stream = s_listen = false;
}

/* ------------------------------------------------------------------ keys */
static void format(void)
{
	s_keep.format = s_keep.format == SSTV_F_PACK ? SSTV_F_RGB565 : SSTV_F_PACK;
	keep();
	decoder(s_m->link.id);
	save();
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT) {
		if (!s_entry_n)
			return APPS_EXIT;
		s_entry_n = 0;                   // the digits go, the app stays
		return APPS_STAY;
	}
	if (!s_listen)
		return APPS_STAY;
	if (d >= 0)
		digit(d);
	else if (k == KEY_UP || k == KEY_DOWN)
		step(k == KEY_UP ? OFF_STEP : -OFF_STEP);
	else if (k == KEY_VM) {
		s_keep.src = SRC_NEXT[s_keep.src];
		if (s_keep.src == SRC_TYPED && !s_keep.typed)
			s_keep.src = SRC_NEXT[SRC_TYPED];
		tune();
		save();
	} else if (k == KEY_MENU) {
		s_keep.flat = !s_keep.flat;
		filters();
		save();
	} else if (k == KEY_AB)
		s_diag = !s_diag;
	else if (k == KEY_HASH && !s_in)     // a claimed # comes as edges
		format();
	else if (k == KEY_STAR) {
		if (!s_diag) {                   // with the counters shown, only they start again
			s_wipe = true;
			s_row = false;
		}
		s_note = 0;
		s_ovr = s_left = s_gap = s_work = s_draw = s_low = 0;
	}
	return APPS_STAY;
}

static void hash_edges(void)
{
	InputEdge_t e[4];
	uint8_t n;

	while (s_in && (n = s_in->edges(e, 4)) != 0)
		for (uint8_t i = 0; i < n; i++)
			if (e[i].contact == KEY_HASH && e[i].down && s_listen)
				format();
}

/* ------------------------------------------------------------------ the tick */
static void fill(uint32_t raw, unsigned got, bool lost)  // raw: the time since the last drain, which gave got samples
{
	int16_t x[CHUNK];
	uint64_t due;
	int32_t miss;

	if (lost) {                          // after an overflow, from the start
		s_filling = false;
		return;
	}
	if (!s_filling) {
		s_filling = true;
		s_lag = s_least = 0;
		s_due = 0;
		return;
	}
	due = (uint64_t)raw * WIRE_RATE + s_due;
	s_due = (uint32_t)(due % SYSTEM_TicksPerSec());
	s_lag += (int32_t)(due / SYSTEM_TicksPerSec()) - (int32_t)got;
	if (s_lag < s_least)
		s_least = s_lag;
	miss = s_lag - s_least - (int32_t)WIRE_BLOCK;    // a block may be under way
	if (miss < 8)
		return;
	s_lag -= miss;
	for (unsigned i = 0; i < CHUNK; i++)
		x[i] = s_held;
	for (; miss > 0; miss -= (int32_t)CHUNK)
		SSTV_Feed(&s_m->rx, x, miss < (int32_t)CHUNK ? (unsigned)miss : CHUNK);
}

static void drain(void)
{
	int16_t *r = s_m->ring, x[CHUNK];
	uint32_t now = SYSTEM_Raw(), raw = now - s_t, gap = ms_of(raw), used, all;
	unsigned n, got = 0;
	bool lost;

	s_t = now;
	if (gap > s_gap)
		s_gap = gap;
	do {
		for (n = 0; n < CHUNK && r[s_rd] != EMPTY; n++) {
			x[n] = r[s_rd];
			r[s_rd] = EMPTY;
			s_rd = (s_rd + 1u) % RING;
		}
		SSTV_Feed(&s_m->rx, x, n);
		if (n)
			s_held = x[n - 1u];
		got += n;
	} while (n == CHUNK && got < RING);
	lost = got >= RING || gap * (WIRE_RATE / 1000u) >= RING;   // the wire went round the ring: samples lost
	if (lost)
		s_ovr++;
	fill(raw, got, lost);
	used = SYSTEM_Raw() - now;
	s_busy += used;
	s_got += got;
	used = ms_of(used);
	if (used > s_work)
		s_work = used;
	all = now - s_cpu_t;
	if (all >= SYSTEM_TicksPerSec()) {
		s_cpu = (uint8_t)(s_busy / (all / 100u));
		s_rate = (uint32_t)((uint64_t)s_got * SYSTEM_TicksPerSec() / all);
		if (!s_low || s_rate < s_low)
			s_low = s_rate;
		s_busy = s_got = 0;
		s_cpu_t = now;
	}
}

static void phone(void)
{
	uint32_t now = SYSTEM_Ms();
	uint8_t f[SSTV_WIRE_MAX];
	bool more, joined;

	more = SSTV_LinkSend(BLE_Room(), BLE_Idle());
	BLE_Fast(s_keep.format == SSTV_F_PACK || (more && SSTV_State(&s_m->rx) == SSTV_S_WAIT));   // what is left of a picture: nothing to disturb
	BLE_Tick();
	joined = BLE_Joined();
	if (joined)
		SSTV_LinkAgain();
	if (joined || now - s_start_t >= 5000u) {
		SSTV_LinkStart();
		s_start_t = now;
	}
	if (now - s_status_t >= 1000u) {
		s_status_t = now;
		if (BLE_Listening()) {
			int dbm = RADIO_ProbeLevel() / 2 - 160;
			SSTV_Out(SSTV_T_STATUS, f, SSTV_Status(f, SSTV_State(&s_m->rx), (int8_t)(dbm < -128 ? -128 : dbm > 127 ? 127 : dbm), SSTV_Snr(&s_m->rx)));
		}
	}
}

static bool line(unsigned i, const char *t, uint16_t c)   // true: it was drawn
{
	char *was = s_m->shown[i];
	unsigned k = 0;

	while (k < 21u && t[k] && t[k] == was[k])
		k++;
	if (c == s_m->shown_c[i] && t[k] == was[k])
		return false;
	for (k = 0; k < 21u && t[k]; k++)
		was[k] = t[k];
	was[k] = 0;
	s_m->shown_c[i] = c;
	UI_PrintPadded(t, 1, (uint8_t)(TEXT_Y + 9u * i), c, COLOR_BG, 21);
	return true;
}

static bool text(void)
{
	char b[96], *o;                      // more than a line: line() cuts at 21
	const Sstv_t *rx = &s_m->rx;

	if (s_entry_n) {
		o = Put(Put(b, "TYPE "), s_entry);
		for (unsigned i = s_entry_n; i < 6u; i++)
			*o++ = '_';
		Put(o, " KHZ");
	} else if (s_diag)
		PutInt(Put(PutInt(Put(b, "S"), (int)s_rate), " MIN "), (int)s_low);
	else {
		o = Put(APPS_FormatMhz(b, s_freq), SRC_NAME[s_keep.src]);
		if (s_off) {                     // "+7.5" in place of the points: there is no room for both
			int32_t a = s_off < 0 ? -s_off : s_off;
			o = PutInt(Put(o, s_off < 0 ? " -" : " +"), (int)(a / 100));
			*o++ = '.';
			*o++ = (char)('0' + a / 10 % 10);
			*o = 0;
		}
		o = Put(o, s_keep.flat ? " FL" : " ST");
		if (!s_off)
			Put(o, s_keep.format == SSTV_F_PACK ? " 320" : " 128");
	}
	if (line(0, b, s_entry_n ? COLOR_WARN : COLOR_ACCENT))
		return true;
	if (s_note || s_why)
		return line(1, s_why ? s_why : s_note, COLOR_WARN);
	if (s_diag) {
		o = PutInt(Put(b, "C"), s_cpu);
		o = PutInt(Put(o, " W"), (int)s_work);
		o = PutInt(Put(o, " G"), (int)s_gap);
		o = PutInt(Put(o, " D"), (int)s_draw);
		o = PutInt(Put(o, " L"), (int)s_left);
		PutInt(Put(o, " Q"), (int)BLE_Dropped());
	} else {
		if (rx->m)
			o = PutInt(Put(PutInt(Put(b, rx->m->mode == SSTV_M_PD120 ? "PD120 " : "ROBOT36 "), rx->pair), "/"), rx->m->pairs);
		else
			o = Put(b, SSTV_State(rx) == SSTV_S_TONE ? "TONE" : "WAIT");
		o = Put(o, !BLE_On() ? " NO BT" : BLE_Listening() ? " BT OK" : BLE_Linked() ? " BT.." : " BT -");
		if (s_ovr)
			PutInt(Put(o, " O"), (int)s_ovr);
	}
	return line(1, b, s_ovr ? COLOR_WARN : rx->m ? COLOR_RX : COLOR_DIM);
}

static void draw(void)                   // one thing a tick
{
	if (s_wipe) {
		s_wipe = false;
		ST7735S_FillRect(0, TOP, LCD_WIDTH, SSTV_RGB_H, COLOR_BG);
	} else if (s_row) {
		s_row = false;
		ST7735S_SetWindow(0, s_row_y, SSTV_RGB_W, 1);
		for (unsigned i = 0; i < SSTV_RGB_W; i++)
			ST7735S_PushPixel((uint16_t)(s_m->row[2u * i] | s_m->row[2u * i + 1u] << 8));
		ST7735S_End();
	} else
		(void)text();
}

static AppsResult_t tick(bool full)
{
	uint32_t t;

	if (full) {
		Clear("SSTV", APP_VERSION);
		if (s_m)
			memset(s_m->shown, 0, sizeof s_m->shown);
	}
	if (!s_m || !s_listen) {
		if (full)
			Print(1, s_why, COLOR_WARN);
		return APPS_STAY;
	}
	if (full)
		s_m->shown_c[0] = s_m->shown_c[1] = COLOR_BG;
	if (s_light)
		s_light->backlight(true);        // the system's timer turns it off behind our back: on again
	hash_edges();
	if (s_stream)
		drain();
	phone();
	if (s_dirty)
		save();
	t = SYSTEM_Raw();
	draw();
	t = ms_of(SYSTEM_Raw() - t);
	if (t > s_draw)
		s_draw = t;
	return APPS_STAY;
}

USER_APP_RX("SSTV", enter, key, tick, leave,
            "SSTV PICTURES BY\nTHE RX WIRE, TO THE\nPHONE BY BLUETOOTH\nV/M: ISS 437, 145,\n  VFO, TYPED\nUP/DOWN: 2.5 KHZ\n6 DIGITS: KHZ\nMENU: FILTERS\n#: PHONE 128/320\nA/B: HOW IT KEEPS UP\n*: CLEAR, A/B: COUNTS\nRECEIVES ONLY");
