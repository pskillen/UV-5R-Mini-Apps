/* Receive uses the core's cached RSSI (0.5 dB units, updated every 10 ms).
 * It sees on/off carriers across the passband, not the pitch of a tone.
 * Practice mode feeds the local keyer envelope into the same timing decoder. */
#include "app/userapp.h"
#include "decoder.h"

CwScratch_t cw_scratch;
#define D (cw_scratch.copy)
#define SPEED (1u << COPY_ROWS)
#define ALL_ROWS (SPEED - 1u)

void COPY_Clear(void)
{
	memset(&D, 0, sizeof D);
	D.dirty = SPEED | ALL_ROWS;
}

/* Discard incomplete symbols on TX, retune or a gap in service. Keep any
 * complete words when the operator answers in QSK. */
void COPY_Pause(void)
{
	D.running = false;
	D.word = D.col != 0;
}

static void append(char c, bool tx)
{
	if (!c)
		return;
	if (c == ' ') {
		D.word = D.col != 0;
		return;
	}
	if (!D.col)
		D.dirty |= ALL_ROWS;
	/* Directions never share a row. RX pauses do not split TX words. */
	bool word = tx ? D.sent_word : D.word;
	if ((D.col && D.tx[D.row] != tx) || D.col >= (word ? 16u : 21u)) {
		if (D.row == COPY_ROWS - 1u) {
			for (unsigned i = 1; i < COPY_ROWS; ++i) {
				memcpy(D.text[i - 1u], D.text[i], sizeof D.text[0]);
				D.tx[i - 1u] = D.tx[i];
			}
			D.dirty |= ALL_ROWS;
		} else {
			D.dirty |= (uint8_t)(1u << D.row);
			D.row++;
		}
		D.col = 0;
	}
	D.tx[D.row] = tx;
	if (word && D.col)
		D.text[D.row][D.col++] = ' ';
	D.word = false;
	D.text[D.row][D.col++] = c;
	D.text[D.row][D.col] = 0;
	D.dirty |= (uint8_t)(1u << D.row);
	if (tx)
		return;
	uint8_t wpm = MORSE_DecWpm(&D.morse);
	if (D.wpm != wpm) {
		D.wpm = wpm;
		D.dirty |= SPEED;
	}
}

/* Pass completed elements to a separate decoder. One discrete down/up
 * pair per mark avoids sampling during synchronous RF waits. The element
 * is already known, so use the decoder's dot/dash lengths and give it
 * exactly one dot of silence. Measure the remaining gap on the real clock. */
void COPY_TxMark(uint32_t now, uint16_t dot, bool dah)
{
	MorseDec_t *d = &D.sent;
	if (!d->n) {
		MORSE_DecReset(d);
		D.sent_word = !D.gap_dot;
	}
	if (d->n < 8u) {                /* saturate invalid long runs at one unknown character */
		(void)MORSE_DecTick(d, true, dah ? d->dash : d->dot);
		(void)MORSE_DecTick(d, false, d->dot);
	}
	D.up = now;
	D.gap_dot = dot;
}

/* Called without a grant. A two-dot gap commits the letter, five
 * dots start the next word. Snapshot the speed at the falling edge. */
void COPY_TxGap(uint32_t now)
{
	uint32_t gap = now - D.up;
	if (!D.gap_dot || gap < 2u * D.gap_dot)
		return;
	if (D.sent.n)
		append(MORSE_DecTick(&D.sent, false, D.sent.dot), true);
	if (gap >= 5u * D.gap_dot)
		D.gap_dot = 0;
}

void COPY_TxAbort(void)
{
	D.sent.n = 0;
	D.gap_dot = 0;
}

/* RX works only on cached carrier strength. The RF driver refreshes it
 * every 10 ms. Use 32 units per half-dB count (64/dB) for the averages. */
static int middle(int a, int b, int c)
{
	if (a > b) {
		int t = a;
		a = b;
		b = t;
	}
	return c < a ? a : c > b ? b : c;
}

static void quiet(RxFilter_t *r, uint16_t ms)
{
	if (r->pending) {
		r->gap += ms;
		if (r->gap > 500)
			r->pending = 0;
	}
	append(MORSE_DecTick(&D.morse, false, ms), false);
}

/* Do not let one noise excursion train the decoder's dot/dash timings.
 * Time the entire mark before passing its duration. A faint first mark
 * can wait up to 500 ms for a confirming neighbour. */
static void complete(RxFilter_t *r, bool automatic)
{
	MorseDec_t *d = &D.morse;
	unsigned mean = r->energy / r->on;
	bool recent = d->hn && d->off_ms <= 6u * d->dot;
	/* In AUTO a long rise (ten high observations) needs 1.75 dB instead
	 * of 2 dB. A confirming neighbour needs 1.5 dB. Keep the 3 dB guard
	 * for isolated marks and the original manual thresholds. */
	bool follows = recent && mean >= 90 && (d->hn < 3 || 2u * r->on >= d->dot);
	unsigned acquire = automatic && r->seen >= 10 ? 112u : 128u;
	bool starts = r->pending ? mean >= (automatic ? 96u : 108u) :
	              mean >= acquire && (r->peak >= 256 || r->seen >= 5);
	if (r->seen < 3 || (!follows && !starts)) {
		quiet(r, (uint16_t)(r->on + r->off));
		return;
	}
	if (r->pending) {
		(void)MORSE_DecTick(d, true, r->pending);
		append(MORSE_DecTick(d, false, r->gap), false);
		/* A long gap may have crossed both a letter and a word boundary. */
		append(MORSE_DecTick(d, false, 0), false);
		r->pending = 0;
	} else if (!recent && mean < 192) {
		r->pending = r->on;
		r->gap = r->off;
		return;
	}
	(void)MORSE_DecTick(d, true, r->on);
	(void)MORSE_DecTick(d, false, r->off);
}

static void carrier(uint16_t raw, uint8_t db, uint16_t ms)
{
	RxFilter_t *r = &D.rx;
	for (unsigned i = 4; i; --i)
		r->raw[i] = r->raw[i - 1];
	r->raw[0] = raw;
	/* The filter decides the middle sample, two readings behind this one.
	 * Split the interval between consecutive observations at its midpoint.
	 * A late call must not give all the time to the old filter output or
	 * count a single RSSI value as a train of identical readings. */
	uint16_t width = (uint16_t)((r->prev_step + r->last_step) / 2u);
	r->prev_step = r->last_step;
	r->last_step = (uint8_t)ms;
	ms = width;
	if (r->samples < 5 && ++r->samples < 5)
		return;
	/* Trim the highest and lowest readings. On strong signals use the
	 * centre-three median for sharp edges with the same 20 ms delay. */
	int lo = 511, hi = 0, sum = 0;
	for (unsigned i = 0; i < 5; i++) {
		int v = r->raw[i];
		if (v < lo) lo = v;
		if (v > hi) hi = v;
		sum += v;
	}
	int mid = (sum - lo - hi) * 32 / 3;
	if (!r->base) {
		r->base = (uint16_t)mid;
		r->deviation = 32;
	}
	/* Bound the effect of the last signal level so a loud station
	 * cannot leave a weak one locked out. Leave hysteresis for fades. */
	int up = db ? db * 64 : 68 + r->deviation * 3 / 4;
	int down = up * 3 / 5;
	int centre = middle(r->raw[1], r->raw[2], r->raw[3]) * 32;
	if (hi * 32 - r->base >= 336 || r->amplitude >= 268)
		mid = centre;
	int delta = mid - r->base;
	int split = (r->amplitude * 9) / 16;
	if (split > up + 64) split = up + 64;
	if (split > up) up = split;
	if (split * 9 / 10 > down) down = split * 9 / 10;
	r->high = delta >= (r->high ? down : up);
	if (r->high) {
		if (r->seen < 10)
			++r->seen;
		if (delta > r->peak)
			r->peak = (uint16_t)delta;
		if (r->on >= 20)
			r->amplitude = (uint16_t)(r->amplitude ? (r->amplitude * 7 + delta) / 8 : delta);
		r->on += (uint16_t)(ms + r->off);
		r->off = 0;
		r->energy += (unsigned)delta * ms;
		if (r->on > 1000)
			COPY_Pause();               /* longest 5 WPM dash is 720 ms */
		return;
	}
	if (r->on) {
		r->off += ms;
		if (r->off >= 20) {            /* bridge one low sample */
			complete(r, !db);
			r->off = r->on = r->peak = 0;
			r->energy = 0;
			r->seen = 0;
		}
		return;
	}
	/* Update the baseline and absolute deviation only between marks.
	 * Follow a large downward step faster after a continuous carrier. */
	int diff = delta;
	if (diff < -192) diff *= 8;
	if (diff > 64) diff = 64;
	if (db && diff > 0 && hi * 32 - r->base >= db * 64)
		diff = 0;
	r->base = (uint16_t)(r->base + (diff + (diff < 0 ? -16 : 16)) / 32);
	int dev = (int)r->raw[2] * 32 - r->base;
	if (dev < 0) dev = -dev;
	if (dev > 160) dev = 160;
	r->deviation = (uint16_t)((31u * r->deviation + dev + 16) / 32);
	if (D.morse.off_ms > 6u * D.morse.dot)
		r->amplitude = 0;
	quiet(r, ms);
}

void COPY_Tick(uint32_t now, uint16_t local_dot, bool down, uint8_t db)
{
	uint32_t ms = now - D.last;
	D.last = now;
	/* In RX a late call can still precede the next edge. Keep the timing
	 * history for at most one dot (40 ms before learning, then 80 ms max).
	 * A longer hole can conceal an element. Never carry an unconfirmed weak
	 * mark across a stall. Retunes, RF activity and LOCAL stay separate. */
	bool reset = !D.running || ms > 24u;
	if (D.running && !local_dot && !D.settle) {
		if (ms > D.longest)
			D.longest = ms < 999u ? (uint16_t)ms : 999u;
		if (ms > 24u) {
			if (D.late < 255u)
				++D.late;
			uint16_t limit = D.morse.hn ? 80u : 40u;
			reset = ms > limit || ms > D.morse.dot || D.rx.pending || D.rx.samples < 5u;
			if (reset && D.resets < 255u)
				++D.resets;
		}
	}
	if (reset) {
		MORSE_DecReset(&D.morse);
		D.word = D.col != 0;
		D.running = true;
		memset(&D.rx, 0, sizeof D.rx);
		D.settle = local_dot ? 0u : 100u;
		if (local_dot) {
			D.morse.dot = local_dot;
			D.morse.dash = (uint16_t)(3u * local_dot);
		}
		return;
	}
	if (!ms)
		return;
	if (!local_dot) {
		if (D.settle) {
			D.settle = ms < D.settle ? (uint8_t)(D.settle - ms) : 0;
			return;
		}
		uint16_t raw = RADIO_Rssi();
		if (!raw || raw > 511u) {
			COPY_Pause();
			return;
		}
		D.rx.phase = (uint8_t)(D.rx.phase + ms);
		if (D.rx.phase >= 10) {
			uint8_t step = (uint8_t)(D.rx.phase / 10u * 10u);
			D.rx.phase -= step;
			carrier(raw, db, step);
		}
		return;
	}
	append(MORSE_DecTick(&D.morse, down, (uint16_t)ms), false);
	if (D.morse.held)       /* continuous carrier or a step up in the noise floor */
		COPY_Pause();
}

/* Keep one copy of the string loop on the PI32V2. */
static __attribute__((noinline)) char *put(char *dest, const char *s)
{
	return Put(dest, s);
}

/* A short guide replaces the text area only. The receiver keeps copying. */
void CW_Line(uint8_t y, const char *s, uint16_t color)
{
	UI_PrintPadded(s, 1, y, color, COLOR_BG, 21);
}

void COPY_Draw(bool full, bool listen, bool local, uint8_t db, uint8_t wpm, bool mode_b,
               bool reverse, bool guide)
{
	char b[22];
	if (full || (D.dirty & SPEED)) {
		char *p = b;
		if (!listen) {
			p = put(APPS_PutInt(p, wpm), mode_b ? "WPM B" : "WPM A");
			p = put(p, reverse ? " REV " : "     ");
		}
		if (local)
			put(p, "PRACTICE");
		else {
			p = put(p, "RX ");
			p = D.wpm ? APPS_PutInt(p, D.wpm) : put(p, "--");
			p = put(p, "WPM");
			if (listen && db)
				put(APPS_PutInt(put(p, "  MENU +"), db), "dB");
			else if (listen)
				put(p, "  MENU AUTO");
		}
		CW_Line(36, b, COLOR_INFO);
	}
	for (unsigned i = 0; i < COPY_ROWS; i++) {
		if (!full && !(D.dirty & (1u << i)))
			continue;
		const char *s = D.text[i];
		if (guide) {
			if (!i) s = "1 QSK  2 LOCAL  3 RX";
			if (i == 1) s = "UP/DN TUNE  4/6 WPM";
			if (i == 2) s = reverse ? "PTT-A DAH  PTT-B DIT" : "PTT-A DIT  PTT-B DAH";
			if (i == 3) {
				s = "7 IAMBIC   8 SWAP";
				if (listen) {
					/* Snapshot on opening RX help, no continuous display traffic. */
					char *p = APPS_PutInt(put(b, "MAX "), D.longest);
					p = APPS_PutInt(put(p, "ms L"), D.late);
					APPS_PutInt(put(p, " R"), D.resets);
					s = b;
				}
			}
			if (i == 4) s = listen ? "MENU LEVEL  9 EQ TEST" : "* WATERFALL";
		} else if (!D.col && i == 1)
			s = local ? "KEY A LETTER" : "WAITING FOR CW";
		CW_Line((uint8_t)(52 + 10 * i), s, guide ? COLOR_INFO :
		        !D.col ? COLOR_DIM : local ? COLOR_TEXT : D.tx[i] ? COLOR_WARN : COLOR_INFO);
	}
	D.dirty = 0;
}
