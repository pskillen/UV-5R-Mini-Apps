/* CW RADIO owns PTT-A and PTT-B. The RF table supplies the 700 Hz receive overlay, sidetone and guarded CW keying
 * at the selected channel's transmit frequency and power. */
#include "app/userapp.h"
#include "app/rf.h"
#include "driver/bk4819.h"
#include "driver/bk4819-regs.h"
#include "driver/st7735s.h"
#include "ui/helper.h"
#include "ui/screen_main.h"
#include "ui/theme.h"
#include "cw.h"
#include "cw_waterfall.h"
#include "keyer.h"
#include "decoder.h"

#define CONTACT_MS  5u                  /* a contact is this long against the 2 ms tick */
#define ARM_MS      250u
/* Four PA-off cycles took up to 17.53 ms on the test NRFB. Allow a 2 ms
 * service tick plus margin. The PA is still keyed only at the gap deadline. */
#define PREP_LEAD_MS 22u
#define PREP_MAX_MS  24u
#define SERVICE_MS  16u
#define TONE_HZ     700u
#define TUNE_STEP   10u                  /* 100 Hz in VFO mode */
#define EQ_ORIGINAL 0xD42Du              /* CW4-PTT's receive treble coefficient */
#define EQ_REFERENCE 0xF50Bu             /* BK4819 v3's documented receive coefficient */

enum { CW_QSK, CW_LOCAL, CW_LISTEN };

typedef struct {
	const InputFeature_t *in;
	const RfFeature_t    *rf;
	Keyer_t   keyer;
	uint32_t  last, changed[2], release, resume_at, dial;
	uint8_t   h, raw, stable, mode, edge_late;  /* h is zero outside a grant */
	bool      active, tx, keyed, ready, armed, reverse, redraw, full, fault, resync, waterfall;
	bool      eq_reference, controls;
	uint8_t   threshold_db;
	const char *why;
} Cw_t;
static Cw_t C __attribute__((section(".ram2.morseapp.cw")));

static uint8_t contacts(void)
{
	uint32_t d = C.in ? C.in->down() : 0;
	return (uint8_t)(((d & INPUT_BIT(INPUT_PTT_A)) ? 1u : 0u) | ((d & INPUT_BIT(INPUT_PTT_B)) ? 2u : 0u));
}

static uint8_t swapped(uint8_t m) { return (uint8_t)(((m & 1u) << 1) | ((m & 2u) >> 1)); }

static void eq_restore(void)
{
	if (C.eq_reference) {
		BK4819_WriteRegister(BK4819_REG_75, EQ_ORIGINAL);
		C.eq_reference = false;
	}
}

static void eq_toggle(void)
{
	if (C.eq_reference) {
		eq_restore();
		C.why = "EQ ORIGINAL";
	} else {
		C.why = "EQ UNAVAILABLE";
		if (RADIO_State() == RADIO_RX_OPEN && BK4819_ReadRegister(BK4819_REG_75) == EQ_ORIGINAL) {
			BK4819_WriteRegister(BK4819_REG_75, EQ_REFERENCE);
			C.eq_reference = BK4819_ReadRegister(BK4819_REG_75) == EQ_REFERENCE;
			if (C.eq_reference)
				C.why = "EQ REFERENCE";
			else
				BK4819_WriteRegister(BK4819_REG_75, EQ_ORIGINAL);
		}
	}
	C.redraw = true;
}

/* Give back the transmit grant. QSK and RX ONLY keep the CW receiver while idle. */
static bool rf_stop(void)
{
	eq_restore();
	if (C.h) {
		if (C.keyed)
			(void)C.rf->key(C.h, false);
		C.rf->cancel();
		C.rf->release(C.h);             /* receive, the VFO fields back, the overlay off (app/rf.c) */
		C.h = 0;
	}
	C.tx = C.keyed = C.ready = false;
	C.edge_late = 0;
	KEYER_Reset(&C.keyer);              /* also after a refused request: no element is left pending */
	return C.rf->overlay(C.mode == CW_LOCAL || C.waterfall ? RF_OVERLAY_OFF : RF_OVERLAY_USB);
}

static bool same(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/* After release, a new press requests a new grant and repeats the core's TX checks. */
static bool may_rearm(const char *why)
{
	return why && (same(why, "SERIAL WAIT") || same(why, "CHANNEL BUSY") || same(why, "CW PLL UNLOCKED"));
}

static bool stop(const char *why)
{
	bool receive = rf_stop();
	if (!C.waterfall) {
		COPY_Pause();
		COPY_TxAbort();
	}
	C.armed = C.resync = false;
	C.fault = !receive || !may_rearm(why);
	C.last = C.release = SYSTEM_Ms();
	C.why = why ? why : "CW STOPPED";
	C.redraw = true;
	return receive;
}

/* The system owns the entire bounded retry sequence. Never issue another
 * request for a failed mark or use its sidetone as an indication of lock. */
static bool prepare_mark(void)
{
	if (C.rf->prepare(C.h))
		return true;
	stop(C.rf->why());
	return false;
}

static bool rearm(void)
{
	if (!stop(C.mode == CW_LISTEN ? "TX OFF" : "RELEASE BOTH TO ARM")) {
		C.why = C.rf->why();
		return false;
	}
	C.fault = false;
	return true;
}

static void recover_timing(void)
{
	COPY_TxAbort();
	COPY_Pause();
	C.rf->cancel();
	if (C.keyed) {
		if (!C.rf->key(C.h, false)) {
			stop(C.rf->why());
			return;
		}
	} else if (C.ready && !rf_stop()) {
		stop(C.rf->why());
		return;
	}
	C.tx = C.keyed = C.ready = false;
	KEYER_Reset(&C.keyer);
	C.last = SYSTEM_Ms();
	C.resume_at = C.last + C.keyer.dot_ms;
	C.resync = true;
	C.redraw = true;
}

/* The request and its session: the channel's frequency, the channel's power, CW. */
/* The refusal text is read before the cleanup: turn the overlay off and why() says OK again. The table returns
 * static strings, so the pointer stays good. */
static bool rf_open(const char **failed)
{
	const Vfo_t *v = APP_Vfo();
	uint8_t h;

	*failed = 0;
	APP_OwnSide();
	if (!C.rf->overlay(RF_OVERLAY_USB)) {
		*failed = C.rf->why();
		return false;
	}
	h = C.rf->request(v->tx_freq ? v->tx_freq : v->freq, RF_POWER_CALIBRATED, RF_MODE_CW, 60000u);
	if (!h) {
		*failed = C.rf->why();
		return false;
	}
	C.h = h;
	if (!C.rf->session(true)) {
		*failed = C.rf->why();
		C.rf->release(h);
		C.h = 0;
		return false;
	}
	return true;
}

/* Called once a tick: the two contacts, debounced in 5 ms (the core's poll keeps them fresh inside RF waits). */
static void sample(uint32_t now)
{
	uint8_t raw = contacts();
	for (unsigned i = 0; i < 2; i++) {
		uint8_t bit = (uint8_t)(1u << i);
		if ((raw ^ C.raw) & bit)
			C.changed[i] = now;
		if (now - C.changed[i] >= CONTACT_MS)
			C.stable = (uint8_t)((C.stable & (uint8_t)~bit) | (raw & bit));
	}
	C.raw = raw;
}

bool CW_Open(const InputFeature_t *in, const RfFeature_t *rf)
{
	if (C.active || !in || !rf || RADIO_State() == RADIO_TX)
		return false;
	if (!in->claim(INPUT_PTT))
		return false;
	APP_OwnSide();
	C = (Cw_t){0};
	C.threshold_db = 0; /* adaptive RX */
	COPY_Clear();
	C.in = in;
	C.rf = rf;
	KEYER_Init(&C.keyer, KEYER_DEFAULT_WPM, KEYER_MODE_A);
	C.last = C.release = SYSTEM_Ms();
	C.raw = contacts();
	C.changed[0] = C.changed[1] = C.last;
	C.active = C.redraw = C.full = true;
	(void)rearm();                     /* QSK starts with receive, then waits for release to arm */
	return true;
}

bool CW_Active(void) { return C.active; }
bool CW_Busy(void) { return C.active; }     /* the screen keeps the 2 ms loop: keying and the 5 ms filter */

void CW_Close(void)
{
	if (!C.active)
		return;
	if (C.waterfall)
		CW_WaterfallClose();
	C.waterfall = false;
	C.mode = CW_LOCAL;
	(void)rf_stop();
	if (C.in)
		C.in->release(INPUT_PTT);       /* a held contact must not become voice PTT after EXIT */
	C.active = false;
}

static void tune_step(bool up)
{
	if (APP_ChannelMode()) {
		APP_Step(up ? 1 : -1);
	} else {
		uint32_t f = APP_Vfo()->freq;
		f = up ? f + TUNE_STEP : f - TUNE_STEP;
		if (f > FREQ_GAP_LO && f < FREQ_GAP_HI)
			f = up ? FREQ_GAP_HI : FREQ_GAP_LO;
		if (!APP_TuneFreq(f))
			return;
	}
	COPY_Clear();
	(void)rearm();
}

bool CW_Key(KEY_Code_t k)
{
	if (!C.active)
		return false;
	if (C.waterfall) {
		AppsResult_t result = CW_WaterfallKey(k);
		if (result == APPS_TUNE || result == APPS_EXIT) {
			CW_WaterfallClose();
			C.waterfall = false;
			COPY_Clear();
			if (result == APPS_TUNE)
				(void)APP_TuneFreq(gAppsTune);
			C.full = true;
			(void)rearm();
		}
		return true;
	}
	if (k == KEY_ACT_EXIT) {
		CW_Close();
		return true;
	}
	if (k == KEY_5 || k == KEY_0 || (k == KEY_ACT_MENU && C.mode == CW_LISTEN)) {
		/* Decoder controls never cancel a mark, request RF or acknowledge faults. */
		if (C.h || KEYER_Busy(&C.keyer) || (C.mode != CW_LISTEN && contacts()))
			return true;
		if (k == KEY_5) {
			C.controls = !C.controls;
		} else if (k == KEY_0) {
			C.controls = false;
			COPY_Clear();
		} else {
			C.threshold_db = !C.threshold_db ? 3 : C.threshold_db == 3 ? 6 : C.threshold_db == 6 ? 10 : 0;
			COPY_Pause();
		}
		C.redraw = true;
		return true;
	}
	if (k == KEY_9 && C.mode == CW_LISTEN) {
		eq_toggle();
		return true;
	}
	if (k == KEY_1 || k == KEY_2 || k == KEY_3) {
		/* Preserve completed receive text on a change between QSK and RX ONLY. */
		if (C.mode == CW_LOCAL || k == KEY_2)
			COPY_Clear();
		C.controls = false;
		C.mode = k == KEY_1 ? CW_QSK : k == KEY_2 ? CW_LOCAL : CW_LISTEN;
		C.full = true;
		(void)rearm();
		return true;
	}
	if (k == KEY_ACT_UP || k == KEY_ACT_DOWN || k == KEY_STAR) {
		if (C.h || KEYER_Busy(&C.keyer) || contacts())
			return true;
		C.controls = false;
		if (k == KEY_STAR) {
			C.waterfall = true;
			if (rearm())
				CW_WaterfallOpen();
			else
				C.waterfall = false;
		} else {
			tune_step(k == KEY_ACT_UP);
		}
		return true;
	}
	if (k != KEY_4 && k != KEY_6 && k != KEY_7 && k != KEY_8)
		return false;
	/* Editing an idle keyer must neither drop a pending mark nor
	 * acknowledge a fault. Only entry, retune and mode keys rearm. */
	if (C.h || C.fault || C.resync || KEYER_Busy(&C.keyer) || C.raw || C.stable || contacts())
		return true;
	C.redraw = true;
	if (C.mode == CW_LOCAL)
		COPY_Pause();
	if (k == KEY_8) {
		C.reverse = !C.reverse;
	} else {
		/* KEYER_SetConfig checks the speed bounds. */
		uint8_t speed = C.keyer.wpm;
		if (k != KEY_7)
			speed = (uint8_t)(speed + (k == KEY_6 ? 1 : -1));
		(void)KEYER_SetConfig(&C.keyer, speed, (KeyerMode_t)(C.keyer.mode ^ (k == KEY_7)));
	}
	return true;
}

/* Only use receive samples between sending runs, never in the short
 * listening gaps. RADIO_Tick does not refresh RSSI during a CW grant. */
static void decode(uint32_t now)
{
	bool local = C.mode == CW_LOCAL;
	if (C.fault || C.resync || C.h ||
	    (!local && (RADIO_State() != RADIO_RX_OPEN ||
	     (C.mode == CW_QSK && (!C.armed || C.raw || C.stable || KEYER_Busy(&C.keyer)))))) {
		COPY_Pause();
		return;
	}
	COPY_Tick(now, local ? C.keyer.dot_ms : 0, local && KEYER_Tone(&C.keyer), C.threshold_db);
	if (!C.controls && !C.redraw && !KEYER_Busy(&C.keyer) && (C.mode == CW_LISTEN || !C.raw))
		COPY_Draw(false, C.mode == CW_LISTEN, local, C.threshold_db, C.keyer.wpm,
		          C.keyer.mode == KEYER_MODE_B, C.reverse, false);
}

void CW_Tick(bool full)
{
	uint32_t now, dt, late;
	uint16_t remaining;
	uint8_t mask;
	bool qsk, pending;
	KeyerEvent_t e;

	if (!C.active)
		return;
	if (C.waterfall) {
		CW_WaterfallTick(full);
		return;
	}
	if (full)
		C.redraw = C.full = true;
	now = SYSTEM_Ms();
	dt = now - C.last;
	if (!dt) {
		if (C.redraw && !KEYER_Busy(&C.keyer))
			CW_Draw();
		return;
	}
	C.last = now;
	sample(now);
	if (C.mode == CW_LISTEN) {
		decode(now);
		if (C.redraw)
			CW_Draw();
		return;
	}

	if (C.h) {
		/* The core can revoke the grant between marks. Read the reason before prepare or key replaces it. */
		const char *why = C.rf->why();
		/* RF revision 2 returns "OK" on success. A new refusal must
		 * stop us too, even if this app predates its description. */
		if (!why || !same(why, "OK")) {
			stop(why);
			return;
		}
	}
	if (C.keyed && RADIO_State() != RADIO_TX) {   /* the core ended it: TOT, the ceiling, the link */
		stop("TX ENDED");
		return;
	}
	if (!C.armed) {
		if (C.raw || C.stable)
			C.release = now;
		else if (!C.fault && now - C.release >= ARM_MS) {
			C.armed = true;
			C.why = 0;
			C.redraw = true;
		}
		if (C.redraw && !KEYER_Busy(&C.keyer))
			CW_Draw();
		return;
	}
	if (C.resync) {
		if ((int32_t)(now - C.resume_at) < 0)
			return;
		C.resync = false;
		C.stable &= C.raw;
		dt = 0;
	}
	if (!C.h && C.mode == CW_QSK)
		COPY_TxGap(now);
	remaining = KEYER_RemainingMs(&C.keyer);
	pending = (C.stable | C.keyer.memory | C.keyer.paddles) != 0;
	/* Recover only after an edge was missed. A slow service tick inside a mark can still meet its deadline. */
	if (remaining && dt > SERVICE_MS && dt > (uint32_t)remaining + 2u &&
	    (KEYER_Tone(&C.keyer) || pending)) {
		recover_timing();
		return;
	}
	mask = C.reverse ? swapped(C.stable) : C.stable;
	KEYER_Input(&C.keyer, mask);
	qsk = C.mode == CW_QSK;
	if (qsk && !C.h && KEYER_Busy(&C.keyer)) {
		const char *why = 0;
		COPY_Pause();
		if (!rf_open(&why)) {
			stop(why);
			return;
		}
	}
	/* gAppsUptimeMs advances only on the next loop. Read the hardware clock
	 * across blocking RF calls so each wait is charged exactly once. */
	if (qsk && C.h && !C.tx && KEYER_Busy(&C.keyer)) {
		if (!prepare_mark())
			return;
		C.tx = C.ready = true;
		now = C.last = SYSTEM_Ms();
		dt = 0;                         /* idle acquisition cannot shorten the first mark */
	} else if (qsk && C.tx && !C.ready && !KEYER_Tone(&C.keyer) &&
	           (C.keyer.paddles | C.keyer.memory) && remaining <= dt + PREP_LEAD_MS) {
		/* If a release was seen during the fall, let the contact filter
		 * settle before committing to a repeat. Preserve a memorised tap. */
		bool releasing = !C.raw && C.stable && (!C.keyer.memory || C.keyer.squeezed);
		if (!releasing || dt >= remaining) {
			uint32_t start = SYSTEM_Ms();
			if (!prepare_mark())
				return;
			C.ready = true;
			now = SYSTEM_Ms();
			dt += now - C.last;
			C.last = now;
			if (now - start > PREP_MAX_MS) {
				recover_timing();
				return;
			}
			/* If a fresh tap arrived very late, start it once ready. No catch-up
			 * burst, truncated mark or replay of contacts after a genuine stall. */
			if (dt > remaining + 2u)
				dt = remaining;
			sample(now);
			KEYER_Input(&C.keyer, C.reverse ? swapped(C.stable) : C.stable);
		}
	}
	late = remaining && dt > remaining ? dt - remaining : 0;
	e = KEYER_Tick(&C.keyer, (uint16_t)(dt > 65535u ? 65535u : dt));
	if (e & KEYER_OVERRUN) {
		recover_timing();
		return;
	}
	if (e & KEYER_ON) {
		if (qsk && (!C.tx || !C.ready)) {
			stop("CW NOT READY");
			return;
		}
		if (!C.rf->sidetone(TONE_HZ, KEYER_RemainingMs(&C.keyer))) {
			stop(C.rf->why());
			return;
		}
		C.last = SYSTEM_Ms();         /* mark starts with the rise, after preparation */
		late += C.last - now;
		C.edge_late = late <= 2u ? (uint8_t)late : 0;
		if (qsk && !C.rf->key(C.h, true)) {
			stop(C.rf->why());
			return;
		}
		C.keyed = qsk;
	}
	/* The gap starts at the falling edge, and the DAC ring is cleared before RX unmutes (21 ms of
	 * queued sidetone would otherwise cover the listening gap). */
	if (e & KEYER_OFF) {
		if (C.rf)
			C.rf->cancel();
		if (C.keyed) {
			if (!C.rf->key(C.h, false)) {
				stop(C.rf->why());
				return;
			}
			/* A refused rise, aborted element or failed fall never reaches the transcript. */
			COPY_TxMark(now, C.keyer.dot_ms, C.keyer.element == KEYER_DAH);
			C.keyed = false;
			C.ready = false;
		}
		/* The fall and RX settle already spent part of this gap. Pay back
		 * at most one service tick of rounding, never shorten a mark. */
		late += C.edge_late;
		C.last = now - (late <= 2u ? late : 0u);
		C.edge_late = 0;
	}
	if (!KEYER_Busy(&C.keyer) && C.h) {
		/* No dial, mode or text change on a normal release. Avoid a
		 * full redraw between letters, but do display a failed restore. */
		if (!rf_stop())
			stop(C.rf->why());
	} else if (!C.h) {
		decode(now);
	}
	if (C.redraw && !KEYER_Busy(&C.keyer))
		CW_Draw();
}

/* Show the dial once. The status line names a separate TX frequency
 * only when one is in use, and never hides a refusal or release prompt. */
static void status(const Vfo_t *v)
{
	const char *s = C.why;
	uint16_t color = C.fault ? COLOR_WARN : COLOR_INFO;
	char b[22];

	if (!s) {
		s = "TX OFF";
		if (C.mode == CW_QSK && !v->rx_only) {
			s = "CW READY";
			color = COLOR_RX;
			if (v->tx_freq && v->tx_freq != v->freq) {
				memcpy(b, "SPLIT TX ", 9);
				UI_FormatFreq(b + 9, v->tx_freq);
				s = b;
				color = COLOR_WARN;
			}
		}
	}
	CW_Line(104, s, color);
	if (color == COLOR_RX) {          /* leave split and fault lines unobstructed */
		UI_PrintString("TX", 94, 104, COLOR_WARN, COLOR_BG, 1);
		UI_PrintString("RX", 112, 104, COLOR_INFO, COLOR_BG, 1);
	}
}

void CW_Draw(void)
{
	const Vfo_t *v = APP_Vfo();
	bool local = C.mode == CW_LOCAL, rx = C.mode == CW_LISTEN;

	/* A zero-time tick during recovery can still own the TX grant. */
	if (!C.active || C.waterfall || C.h)
		return;
	C.redraw = false;
	if (C.full) {
		char title[] = "CW A";
		title[3] = APP_Side();
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar(title, rx ? "RX ONLY" : local ? "LOCAL" : "QSK");
		ST7735S_FillRect(2, 47, 124, 1, COLOR_FAINT);
		C.full = false;
		C.dial = 0;
	}
	if (C.dial != v->freq) {
		char b[12];
		C.dial = v->freq;
		UI_FormatFreq(b, v->freq);
		UI_PrintString(b, 10, 16, COLOR_TEXT, COLOR_BG, 2);
	}
	COPY_Draw(true, rx, local, C.threshold_db, C.keyer.wpm, C.keyer.mode == KEYER_MODE_B,
	          C.reverse, C.controls);
	status(v);
	UI_PrintPadded(C.fault ? "1/2/3 RESET     EXIT" : C.controls ? "5 BACK      EXIT END" : "5 KEYS   0 CLR   * WF",
	               1, 118, COLOR_TEXT, COLOR_BAR, 21);
}
