/* Open-UV5R-Mini: frequency copy (ENABLE_APP_FCOPY), which works as the UV-K5's does (Sean, 2026-11-28; behaviour
 * from the reference only, the code is ours): hold another radio close and key it; this one finds its frequency with
 * the BK4819's frequency counter, then its sub-audio tone, and MENU saves both. F then 4 opens it.
 *
 * The BK4819's frequency scan (UV-K5 community, not checked on this radio): REG_32 = 0x0245 runs it, 0x0244 stops it;
 * REG_0D bit 15 clear = a result, the frequency in 10 Hz = (REG_0D & 0x7FF) << 16 | REG_0E. It only hears a strong
 * signal (a radio a metre or two away). A look every 210 ms; results within 1 kHz of the one before count, and the
 * third such result is the frequency. The K5 opens both of its front ends for this; ours is one or the other, so it
 * takes turns (VHF, UHF) until the first result that counts, then stays. Then the chip's tone scan: a DCS code is
 * taken at once, a CTCSS tone when read three times. 16.5 s without a frequency: SCAN FAIL. Without a tone: SCAN CMP.
 *
 * Keys: MENU save (also while the tone is still looked for: saved without one); in channel mode UP / DOWN or three
 * digits choose the channel, MENU; SAVE? MENU saves. * again, EXIT one step back, then out.
 * Its state is in .ram2 (.bss is full). */
#include "app/userapp.h"
#include "app/app.h"
#include "app/keys.h"
#include "driver/bk4819.h"
#include "driver/st7735s.h"
#include "radio/radio.h"
#include "radio/tones.h"
#include "store/channels.h"
#include "ui/helper.h"
#include "ui/status.h"
#include "ui/theme.h"

#define LOOK_MS 210u
#define FAIL_MS 16500u
#define LINES   5                        /* three at double size (10 columns), two small (21) */

enum { ST_FREQ, ST_TONE, ST_FOUND, ST_FAIL };
enum { ED_NONE, ED_CHANNEL, ED_ASK };

static struct {
	uint32_t f, last;                    /* 10 Hz; f 0 = not found yet */
	uint16_t tone, tone_last, ms, dots_ms, typed;
	uint32_t run_ms;
	int16_t  ch;                         /* where to save, 0-based; -1 = the VFO */
	uint8_t  st, ed, hits, same, dots, looks, digits;
	bool     uhf, rounded;
	const char *said;                    /* SAVED / NOT SAVED */
	uint16_t color[LINES];
	char     shown[LINES][22];           /* what each line shows: only one that changed is drawn (a slow screen
	                                      * makes the keys slow: Sean could not leave with EXIT, 2026-11-28) */
} C __attribute__((section(".ram2.fcopy")));

static char *put(char *o, const char *s) { while (*s) *o++ = *s++; *o = 0; return o; }

static void counter(bool on)
{
	BK4819_WriteRegister(0x32, on ? 0x0245u : 0x0244u);
}

static void line(uint8_t i, uint8_t y, const char *t, uint16_t color)
{
	char *o = C.shown[i];
	uint8_t cols = i < 3 ? 10 : 21;
	bool same = o[0] && C.color[i] == color, end = false;

	for (uint8_t n = 0; n < cols; n++) {
		char c;
		end = end || !t[n];
		c = end ? ' ' : t[n];
		same = same && o[n] == c;
		o[n] = c;
	}
	o[cols] = 0;
	C.color[i] = color;
	if (!same)
		UI_PrintString(o, 2, y, color, COLOR_BG, i < 3 ? 2 : 1);
}

static void draw(bool full)
{
	char b[24], *o;
	const char *why = "", *keys;

	if (full) {
		ST7735S_FillRect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BG);
		UI_TitleBar("FREQ COPY", "");
		UI_PrintString("FREQ", 2, 14, COLOR_DIM, COLOR_BG, 1);
		UI_PrintString("TONE", 2, 46, COLOR_DIM, COLOR_BG, 1);
		for (int i = 0; i < LINES; i++)
			C.shown[i][0] = 0;
	}
	if (C.f) {                           /* 146.52000 */
		o = APPS_PutInt(b, (int)(C.f / 100000u));
		*o++ = '.';
		UI_FormatDec(o, C.f % 100000u, 5);
	} else
		put(b, "***.*****");
	line(0, 24, b, C.f ? COLOR_ACCENT : COLOR_TEXT);

	if (!C.tone)
		put(b, C.st == ST_FOUND ? "NONE" : "******");
	else {
		TONE_Format(b, C.tone);
		if (TONE_Kind(C.tone) == TONE_CTCSS) {
			for (o = b; *o; o++)
				;
			put(o, "HZ");
		}
	}
	line(1, 56, b, C.tone ? COLOR_ACCENT : COLOR_TEXT);

	if (C.ed == ED_ASK)
		put(b, "SAVE?");
	else if (C.ed == ED_CHANNEL) {
		o = put(b, "CH ");
		if (C.digits) {
			UI_FormatDec(o, C.typed, C.digits);
			o += C.digits;
			for (int i = C.digits; i < 3; i++)
				o = put(o, "-");
		} else
			UI_FormatDec(o, (uint32_t)C.ch + 1u, 3);
	} else if (C.said)
		put(b, C.said);
	else if (C.st == ST_FREQ || C.st == ST_TONE) {
		o = put(b, "SCAN");
		for (int i = 0; i <= (C.dots & 3); i++)
			o = put(o, ".");
	} else
		put(b, C.st == ST_FOUND ? "SCAN CMP." : "SCAN FAIL.");
	line(2, 80, b, C.ed ? COLOR_WARN : C.st == ST_FAIL ? COLOR_TX : COLOR_TEXT);

	if (C.ed == ED_ASK) {
		o = put(b, "INTO ");
		if (C.ch >= 0) {
			o = put(o, "CHANNEL ");
			APPS_PutInt(o, C.ch + 1);
		} else
			put(o, "THE VFO");
		why = b;
		keys = "MENU YES  EXIT NO";
	} else if (C.ed == ED_CHANNEL) {
		Channel_t c;
		why = C.digits ? "" : CHANNEL_Load((uint16_t)C.ch, &c) ? "IN USE: REPLACES IT" : "EMPTY";
		keys = "UP DN 0-9  MENU OK";
	} else if (C.st == ST_FREQ) {
		why = "ANOTHER RADIO CLOSE,";
		keys = "PRESS ITS PTT";
	} else if (C.st == ST_FAIL) {
		why = "NOTHING HEARD";
		keys = "* AGAIN   EXIT";
	} else
		keys = "MENU SAVE  * AGAIN";
	line(3, 106, why, COLOR_DIM);
	line(4, 118, keys, COLOR_DIM);
}

/* the front end for the band (ProbeRssi sets it and turns the receiver on there), and the counter from the start */
static void look(void)
{
	(void)RADIO_ProbeRssi(C.uhf ? 44600000u : 14600000u, 0);
	counter(false);
	counter(true);
}

static void restart(void)
{
	C.st = ST_FREQ;
	C.ed = ED_NONE;
	C.f = C.last = 0;
	C.tone = C.tone_last = 0;
	C.hits = C.same = C.dots = C.looks = C.digits = 0;
	C.ms = C.dots_ms = C.typed = 0;
	C.run_ms = 0;
	C.rounded = false;
	C.said = 0;
	look();
}

static void enter(void)
{
	RADIO_ProbeBegin();                  /* the receiver is ours: audio off */
	C.uhf = gVfo.freq >= 30000000u;
	C.ch = -1;
	restart();
}

static void leave(void)
{
	counter(false);
	RADIO_ProbeEnd();                    /* REG_51 and the VFO back (RADIO_Apply) */
}

/* the first MENU: to 2.5 or 6.25 kHz, whichever is nearer */
static void to_step(void)
{
	uint32_t a = (C.f + 125u) / 250u * 250u, b = (C.f + 312u) / 625u * 625u;
	uint32_t da = a > C.f ? a - C.f : C.f - a, db = b > C.f ? b - C.f : C.f - b;

	if (!C.rounded)
		C.f = db < da ? b : a;
	C.rounded = true;
}

static void menu(void)
{
	C.said = 0;
	if (!C.f) {
		RADIO_Beep(500, 120);
		return;
	}
	switch (C.ed) {
	case ED_NONE:
		to_step();
		C.st = ST_FOUND;                 /* the tone is not looked for any more */
		C.ch = APP_ChannelMode() ? (int16_t)APP_Channel() : (int16_t)-1;
		C.ed = C.ch >= 0 ? ED_CHANNEL : ED_ASK;
		break;
	case ED_CHANNEL:
		if (C.digits) {                  /* fewer than three: as typed */
			C.digits = 0;
			if (!C.typed) {
				RADIO_Beep(500, 120);
				break;
			}
			C.ch = (int16_t)(C.typed - 1u);
		}
		C.ed = ED_ASK;
		break;
	default:
		C.said = APP_CopySave(C.f, C.tone, C.ch) ? "SAVED" : "NOT SAVED";
		C.ed = ED_NONE;
		break;
	}
}

static AppsResult_t key(KEY_Code_t k)
{
	int d = KEY_Digit(k);

	if (k == KEY_ACT_EXIT) {
		if (C.ed == ED_CHANNEL && C.digits) {
			C.digits--;
			C.typed = (uint16_t)(C.typed / 10u);
		} else if (C.ed)
			C.ed = ED_NONE;
		else
			return APPS_EXIT;
	} else if (k == KEY_STAR)
		restart();
	else if (k == KEY_ACT_MENU)
		menu();
	else if (C.ed == ED_CHANNEL && (k == KEY_ACT_UP || k == KEY_ACT_DOWN)) {
		C.digits = 0;
		C.ch = (int16_t)((C.ch + (int)CHANNEL_COUNT + (k == KEY_ACT_UP ? 1 : -1)) % (int)CHANNEL_COUNT);
	} else if (C.ed == ED_CHANNEL && d >= 0) {
		C.typed = (uint16_t)((C.digits ? C.typed * 10u : 0u) + (unsigned)d);
		if (++C.digits == 3) {
			C.digits = 0;
			if (C.typed)
				C.ch = (int16_t)(C.typed - 1u);
			else
				RADIO_Beep(500, 120);
		}
	}
	draw(false);
	return APPS_STAY;
}

static void look_freq(void)
{
	uint16_t hi = BK4819_ReadRegister(0x0D);
	bool near = false;

	if (!(hi & 0x8000u)) {
		uint32_t f = (uint32_t)(hi & 0x7FFu) << 16 | BK4819_ReadRegister(0x0E);
		uint32_t d = f > C.last ? f - C.last : C.last - f;
		bool ok = f >= FREQ_MIN && f <= FREQ_GAP_LO;

		near = ok && C.last && d < 100u;
		C.hits = near ? (uint8_t)(C.hits + 1u) : 0;
		C.last = ok ? f : 0;
		if (C.hits >= 3u) {
			counter(false);
			C.f = f;
			C.uhf = f >= 30000000u;
			(void)RADIO_ProbeRssi(f, 3200);
			BK4819_CssScanStart();
			C.st = ST_TONE;
			C.run_ms = 0;
			return;
		}
	}
	if (near)
		C.looks = 0;
	else if (++C.looks >= 3u) {          /* three looks with nothing that counts: the other front end */
		C.looks = 0;
		C.uhf = !C.uhf;
	}
	look();
}

/* The scan goes on until it has a result, and only then starts again, as the K5: it can need more than one look to
 * hear a tone (restarted at every look it found none: Sean on a radio, 2026-11-28). A DCS word that is no code (a
 * CTCSS tone can look like one) doesn't hide the CTCSS result. */
static void look_tone(void)
{
	uint32_t v = 0;
	uint16_t t = 0, r;

	switch (BK4819_CssScanRead(&v)) {
	case BK4819_TONE_DCS_N:
		C.tone = TONE_FromDcsWord(v);
		if (C.tone) {
			C.st = ST_FOUND;
			return;
		}
		r = BK4819_ReadRegister(0x68);
		if (!(r & 0x8000u))
			t = TONE_FromCtcss((r & 0x1FFFu) * 100000u / 206489u);
		break;
	case BK4819_TONE_CTCSS:
		t = TONE_FromCtcss(v);
		break;
	default:
		return;                          /* still listening */
	}
	if (t) {
		C.same = t == C.tone_last ? (uint8_t)(C.same + 1u) : 0;
		C.tone_last = t;
		if (C.same >= 2u) {
			C.tone = t;
			C.st = ST_FOUND;
			return;
		}
	}
	BK4819_CssScanStart();               /* once more */
}

static AppsResult_t tick(bool full)
{
	if (C.st == ST_FREQ || C.st == ST_TONE) {
		C.run_ms += APP_TICK_MS;
		if ((C.ms = (uint16_t)(C.ms + APP_TICK_MS)) >= LOOK_MS) {
			C.ms = 0;
			if (C.st == ST_FREQ)
				look_freq();
			else
				look_tone();
		}
		if (C.run_ms >= FAIL_MS) {
			if (C.st == ST_FREQ) {
				counter(false);
				C.st = ST_FAIL;
			} else if (C.st == ST_TONE)
				C.st = ST_FOUND;         /* a frequency, no tone */
		}
		if ((C.dots_ms = (uint16_t)(C.dots_ms + APP_TICK_MS)) >= 500u) {
			C.dots_ms = 0;
			C.dots++;
		}
	}
	if (full || C.st != ST_FOUND)
		draw(full);
	return APPS_STAY;
}

USER_APP_FULL("FREQ COPY", enter, key, tick, leave, false, false,
	"ANOTHER RADIO CLOSE\nPRESS ITS PTT\nMENU  SAVE\nUP/DN  CHANNEL\n0-9  CHANNEL\n*  START AGAIN\n"
	"EXIT  BACK", 0);
