// See sstv_core.h.
#include "sstv_core.h"
#include "sstv_proto.h"

#define BLK      10u                 // steps in a block: 1.667 ms
#define N30      18u                 // blocks in a VIS bit
#define VIS_BACK 162u                // blocks from the end of the start bit to the end of the stop bit
#define Q_PULSE  90u                 // of 255: a pulse when nothing is known yet
#define M_PULSE  4u                  // and its size, a block: about 4 of the converter's steps, a signal has about 130. Below it is silence
#define Q_TRACK  38u                 // where one is expected; noise alone has 4 on average
#define Q_TRACK9 64u                 // the same of a 9 ms pulse: noise has 9
#define Q_FIRST9 30u                 // and of the first one after a header, whose time lost samples can move by 4 ms
#define Q_WHOLE9 200u                // below, a 9 ms pulse is noisy or has lost samples
#define Q_VIS    20u                 // of the start and stop bits: samples lost with Bluetooth take it below 60, the code has to be right too
#define VIS_SUM  1300                // of 8 * 256: how well the bits fit a mode's code
#define VIS_WEAK 40                  // of 256: one bit may be wrong, if it is this unsure. Other modes' codes differ in two
#define K_MAX    20                  // pulses the timing is a mean of, about
#define K_MAX9   32                  // the same of 9 ms pulses
#define K_SURE   16                  // 9 ms pulses after which the timing is trusted over a long loss
#define UNSURE   150000u             // before that, 10 us without a pulse end the picture
#define JUMP9    (10 * 256)          // steps, of 256: a lost block of samples moves a pulse by 8
#define VOTES    4u                  // periods heard to tell a pair's two apart
#define VOTES_MIN 256                // of 508: they alternate as they should
#define ONE      65536
#ifndef SSTV_FIR
#define SSTV_FIR 2                   // moving averages of three steps in the low-pass filter
#endif

static const SstvMode_t MODES[] = {
	{ 95, SSTV_M_PD120, 248, 50848, 2000, 400000, 1, 4, { SSTV_P_Y1, SSTV_P_RY, SSTV_P_BY, SSTV_P_Y2 },
	  { 2208, 14368, 26528, 38688 }, { 12160, 12160, 12160, 12160 }, 0, 0, 0 },
	{ 8, SSTV_M_ROBOT36, 120, 15000, 900, 1200000, 2, 2, { SSTV_P_Y1, SSTV_P_RY, SSTV_P_Y2, SSTV_P_BY },
	  { 1200, 10600, 1200, 10600 }, { 8800, 4400, 8800, 4400 }, 10050, 350, -1 },
};
static const uint8_t PULSE_N[2] = { 12, 6 };   // blocks looked at for a pulse of 20 and of 9 ms
#define NMODES (sizeof MODES / sizeof MODES[0])

// round(127 cos(2 pi k / 240)), a quarter more for the sine; 1900 Hz is 19 of 240 a sample
static const int8_t COS240[300] = {
	127, 127, 127, 127, 126, 126, 125, 125, 124, 123, 123, 122, 121, 120, 119, 117, 116, 115, 113, 112,
	110, 108, 107, 105, 103, 101, 99, 97, 94, 92, 90, 87, 85, 82, 80, 77, 75, 72, 69, 66,
	64, 61, 58, 55, 52, 49, 46, 42, 39, 36, 33, 30, 26, 23, 20, 17, 13, 10, 7, 3,
	0, -3, -7, -10, -13, -17, -20, -23, -26, -30, -33, -36, -39, -42, -46, -49, -52, -55, -58, -61,
	-63, -66, -69, -72, -75, -77, -80, -82, -85, -87, -90, -92, -94, -97, -99, -101, -103, -105, -107, -108,
	-110, -112, -113, -115, -116, -117, -119, -120, -121, -122, -123, -123, -124, -125, -125, -126, -126, -127, -127, -127,
	-127, -127, -127, -127, -126, -126, -125, -125, -124, -123, -123, -122, -121, -120, -119, -117, -116, -115, -113, -112,
	-110, -108, -107, -105, -103, -101, -99, -97, -94, -92, -90, -87, -85, -82, -80, -77, -75, -72, -69, -66,
	-64, -61, -58, -55, -52, -49, -46, -42, -39, -36, -33, -30, -26, -23, -20, -17, -13, -10, -7, -3,
	0, 3, 7, 10, 13, 17, 20, 23, 26, 30, 33, 36, 39, 42, 46, 49, 52, 55, 58, 61,
	64, 66, 69, 72, 75, 77, 80, 82, 85, 87, 90, 92, 94, 97, 99, 101, 103, 105, 107, 108,
	110, 112, 113, 115, 116, 117, 119, 120, 121, 122, 123, 123, 124, 125, 125, 126, 126, 127, 127, 127,
	127, 127, 127, 127, 126, 126, 125, 125, 124, 123, 123, 122, 121, 120, 119, 117, 116, 115, 113, 112,
	110, 108, 107, 105, 103, 101, 99, 97, 94, 92, 90, 87, 85, 82, 80, 77, 75, 72, 69, 66,
	64, 61, 58, 55, 52, 49, 46, 42, 39, 36, 33, 30, 26, 23, 20, 17, 13, 10, 7, 3,
};
// the same of 60; 700 Hz is 7 of 60 a step
static const int8_t COS60[75] = {
	127, 126, 124, 121, 116, 110, 103, 94, 85, 75, 64, 52, 39, 26, 13, 0, -13, -26, -39, -52,
	-63, -75, -85, -94, -103, -110, -116, -121, -124, -126, -127, -126, -124, -121, -116, -110, -103, -94, -85, -75,
	-64, -52, -39, -26, -13, 0, 13, 26, 39, 52, 64, 75, 85, 94, 103, 110, 116, 121, 124, 126,
	127, 126, 124, 121, 116, 110, 103, 94, 85, 75, 64, 52, 39, 26, 13,
};
static const int16_t COS6[6] = { 256, 128, -128, -256, -128, 128 };   // 100 Hz a block
static const int16_t SIN6[6] = { 0, 222, 222, 0, -222, -222 };

static uint32_t root(uint32_t v)
{
	uint32_t r = 0, b = 1u << 30;

	while (b > v)
		b >>= 2;
	for (; b; b >>= 2) {
		if (v >= r + b) {
			v -= r + b;
			r = (r >> 1) + b;
		} else
			r >>= 1;
	}
	return r;
}

static uint32_t size(SstvC_t c, unsigned sh)
{
	int32_t a = c.re >> sh, b = c.im >> sh;

	return root((uint32_t)(a * a) + (uint32_t)(b * b));
}

static uint32_t steps(uint32_t t10us)    // 10 us to 16.16 steps
{
	return (uint32_t)((uint64_t)t10us * 98304u / 25u);
}

static uint8_t share(uint32_t m, unsigned blocks, uint64_t e)   // how much of the energy is at 1200 Hz, of 255
{
	uint64_t v = e ? (uint64_t)m * m * 26u / (blocks * e) : 0;

	return v > 255u ? 255u : (uint8_t)v;
}

/* ---------------------------------------------------------------- the points */
static uint8_t level(SstvC_t c)          // the mean frequency of the summed steps: 1500 Hz is 0, 2300 Hz 255
{
	int32_t t, t2, a, v;

	while (c.re > 0x3FFFF || c.im > 0x3FFFF || c.im < -0x3FFFF) {
		c.re >>= 1;
		c.im >>= 1;
	}
	if (c.re <= 0 || c.im >= c.re / 2 || c.im <= -(c.re / 2))
		return c.im > 0 ? 255 : 0;
	t = c.im * 4096 / c.re;              // the tangent, of 4096: at most a half
	t2 = t * t >> 12;
	a = t - (t * ((1365 - (t2 * 819 >> 12)) * t2 >> 12) >> 12);   // atan: t - t^3/3 + t^5/5
	v = (32640 + a * 19 + (a * 12 >> 8) + 128) >> 8;              // 255 levels are 0.8378 rad: 19.026 of 256 a unit
	return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void finish(Sstv_t *s, uint8_t flags)
{
	uint16_t pairs = s->pair;
	bool began = !s->vote;

	flags |= s->flags;
	s->m = 0;
	s->in = false;
	s->seg = 4;
	s->pu[0].ncand = s->pu[1].ncand = 0;
	s->pu[0].hot = s->pu[1].hot = 0;
	s->vote = 0;
	if (began)
		SSTV_OnEnd(pairs, flags);
}

static void seg_start(Sstv_t *s)         // the plane's place in this period, stretched as the period is
{
	const SstvMode_t *m = s->m;
	unsigned i = s->turn * m->segs + s->seg;
	uint32_t at = s->vote ? m->sep : m->at[i], len = s->vote ? m->sep_len : m->len[i];

	s->sw = s->vote ? 1u : len < m->len[0] ? (uint16_t)(s->w / 2u) : s->w;
	s->edge = s->line + (uint32_t)((uint64_t)s->p * at / m->period);    // where the first point starts
	s->step = (uint32_t)((uint64_t)s->p * len / ((uint64_t)m->period * s->sw));
	s->x = 0;
	s->in = false;
}

static void point(Sstv_t *s)
{
	const SstvMode_t *m = s->m;

	s->row[s->x++] = level(s->acc);
	s->acc.re = s->acc.im = 0;
	s->edge += s->step;
	if (s->x < s->sw)
		return;
	if (s->vote) {
		s->votes = (int16_t)(s->votes + (s->turn ? 128 - s->row[0] : s->row[0] - 128));
		s->seg = 4;
		s->in = false;
		return;
	}
	if (s->sw < s->w)
		for (unsigned i = s->w; i--; )
			s->row[i] = s->row[i / 2u];
	SSTV_OnPlane(s->pair, m->plane[s->turn * m->segs + s->seg], s->row, s->w);
	if (++s->seg < m->segs) {
		seg_start(s);
		return;
	}
	s->seg = 4;
	s->in = false;
	if (s->turn + 1u == m->turns && ++s->pair == m->pairs)
		finish(s, 0);
}

static void picture(Sstv_t *s, uint32_t now, int32_t re, int32_t im)   // the product of two steps, half a step before now
{
	uint32_t t = now - ONE / 2;

	if (!s->in) {
		if ((int32_t)(t - s->edge) < 0)
			return;
		s->in = true;
		s->edge += s->step;              // from here on: where the point ends
		s->acc.re = s->acc.im = 0;
	}
	while ((int32_t)(t - s->edge) >= 0) {
		point(s);
		if (s->seg > 3u)
			return;
		if (!s->in) {
			if ((int32_t)(t - s->edge) < 0)
				return;
			s->in = true;
			s->edge += s->step;
		}
	}
	s->acc.re += re;
	s->acc.im += im;
}

static void period_start(Sstv_t *s)      // the pulse at s->t is behind us: its planes follow
{
	while (s->m && s->seg < 4u && s->pair < s->m->pairs && s->in)   // a row the last period still owes
		point(s);
	if (!s->m)
		return;
	s->line = s->t;
	s->t += s->p;
	s->turn = s->turn + 1u < s->m->turns ? s->turn + 1u : 0;
	s->seg = 0;
	if (s->vote && !--s->vote) {
		if (s->votes > -VOTES_MIN && s->votes < VOTES_MIN) {
			s->vote = 1;                 // no such tones: not a picture, nobody has heard of it yet
			finish(s, SSTV_END_LOST);
			return;
		}
		s->turn ^= s->votes > 0;         // 2300 Hz where 1500 was expected
		SSTV_OnStart(s->m, s->flags);
		if (s->turn)
			s->seg = 4;                  // the second half of a pair: the picture starts with the next one
	}
	if (s->seg < 4u)
		seg_start(s);
	for (unsigned i = 0; i < 4u; i++)
		s->g[i].re = s->g[i].im = 0;
	s->ge = 0;
	s->gn = 0;
	s->first = 0;
}

static void begin(Sstv_t *s, const SstvMode_t *m, uint32_t t, uint32_t p, uint8_t flags)
{
	if (s->m)
		finish(s, SSTV_END_LOST);
	s->m = m;
	s->t = t;
	s->p = p;
	s->flags = flags;
	s->pair = 0;
	s->miss = 0;
	s->k = 2;                            // of a line through two pulses: all of the first error is taken
	s->q8 = 128;
	s->half = (int16_t)(m->sync * 3u / 100u);
	s->turn = m->turns - 1u;
	s->vote = m->sep && (flags & SSTV_END_NOSTART) ? VOTES + 1u : 0;
	s->votes = 0;
	s->seg = 4;
	s->in = false;
	for (unsigned i = 0; i < 4u; i++)
		s->g[i].re = s->g[i].im = 0;
	s->ge = 0;
	s->gn = 0;
	if (!s->vote)
		SSTV_OnStart(m, flags);
}

/* ---------------------------------------------------------------- the pulses of a picture */
static void pulse(Sstv_t *s)
{
	SstvC_t e = { s->g[0].re + s->g[1].re, s->g[0].im + s->g[1].im };   // around the leading edge
	SstvC_t l = { s->g[2].re + s->g[3].re, s->g[2].im + s->g[3].im };   // around the trailing one
	SstvC_t c = { s->g[1].re + s->g[2].re, s->g[1].im + s->g[2].im };   // the pulse
	uint32_t mc = size(c, 12);
	int32_t me = (int32_t)size(e, 12), ml = (int32_t)size(l, 12);
	uint64_t q = s->ge ? (uint64_t)mc * mc * 2070u / ((uint32_t)s->half * s->ge) : 0;   // 255 when all of it is 1200 Hz
	int32_t d = 0, k = s->k, half = s->half;
	uint32_t want = steps(s->m->period);   // no clock is off by more than 1 %: two pulses moved by lost samples could say so

	if (q > 255u)
		q = 255u;
	if (s->first) {                      // after the VIS header: 1200 Hz before the pulse too, so only its end tells
		if (half < 60)
			s->k = 1;                    // most of a short one is over by now: the next pulse is the first measured
		else if (me > 0 && s->gn > 20u)
			d = ml * (int32_t)s->gn * 256 / me - half * 256;
		d = d > 16 * 256 ? 16 * 256 : d < -16 * 256 ? -16 * 256 : d;
		s->t += (uint32_t)(d * 256);
	} else {
		s->q8 = (uint8_t)((s->q8 * 7u + (uint32_t)q + 4u) / 8u);
		if (q >= (half >= 60 ? Q_TRACK : k > 1 ? Q_TRACK9 : Q_FIRST9) && me + ml > 0) {
			d = (ml - me) * half * 256 / (me + ml);   // steps late, of 256
			d = d > half * 256 ? half * 256 : d < -half * 256 ? -half * 256 : d;
			d -= (int32_t)((uint64_t)s->p * s->m->sync / (2u * s->m->period) >> 8) - half * 256;   // a longer pulse's middle
			d -= s->m->late * 256;
			if (half < 60 && k > 2)      // samples lost inside a short pulse: it must not carry the timing away
				d = d > JUMP9 ? JUMP9 : d < -JUMP9 ? -JUMP9 : d;
			// a straight line fitted to all the pulses so far, then to about the last K_MAX. d is of 256, t and p of 65536
			s->t += (uint32_t)(d * 512 * (2 * k - 1) / (k * (k + 1)));
			if (k > 1) {
				int32_t j = half >= 60 ? k : q < Q_WHOLE9 ? k + 4 : k + 1;   // short ones: the nominal period counts too, more so
				s->p += (uint32_t)(d * 1536 / (j * (j + 1)) / (1 + s->miss));   // when the pulse is damaged
			}
			s->p = s->p < want - want / 100u ? want - want / 100u : s->p > want + want / 100u ? want + want / 100u : s->p;
			if (s->k < (half < 60 ? K_MAX9 : K_MAX))
				s->k++;
			s->miss = 0;
		} else if (++s->miss * s->m->period >= (half < 60 && k < K_SURE ? UNSURE : s->m->lost)) {
			finish(s, SSTV_END_LOST);
			return;
		} else if (k == 1 && (me > 4 * ml || ml > 4 * me))   // not one since the header: half a pulse to where the tone is
			s->t += (uint32_t)((me > ml ? -half : half) * ONE);
	}
	period_start(s);
}

static void track(Sstv_t *s, uint32_t now, SstvC_t c, uint32_t e)
{
	int32_t d = (int32_t)(now - s->t) >> 16, half = s->half;
	unsigned w, fade = half < 60 ? 4u : 5u;

	if (d < -half)
		return;
	if (d >= 3 * half) {
		pulse(s);
		return;
	}
	w = d < 0 ? 0u : d < half ? 1u : d < 2 * half ? 2u : 3u;
	d = d < 0 ? d + half : 3 * half - 1 - d;     // the outer windows fade out: cut off sharply, what the
	                                             // picture holds next to the pulse moved it by up to 1.5 of 640 points
	if (d < 1 << fade && !s->first) {
		c.re = (c.re >> fade) * d;
		c.im = (c.im >> fade) * d;
	}
	s->g[w].re += c.re;
	s->g[w].im += c.im;
	if (w < 2u)
		s->gn++;
	if (w == 1u || w == 2u)
		s->ge += e >> 6;
}

/* ---------------------------------------------------------------- finding a picture */
static int32_t lean(uint32_t before, uint32_t peak, uint32_t after, int32_t n)   // a triangle's top between blocks, 16.16 steps
{
	int32_t d = peak ? ((int32_t)after - (int32_t)before) * n * 256 / (int32_t)(2u * peak) : 0;

	d = d > 128 ? 128 : d < -128 ? -128 : d;
	return d * (int32_t)BLK * 256;
}

static void found_pulse(Sstv_t *s, SstvPulse_t *u, uint32_t t)   // pulses whole periods apart are a picture: two of 20 ms, or four of 9
{
	unsigned need = u == s->pu ? 1u : 3u, most = need > 1u ? SSTV_CAND : 3u, n0 = need > 1u ? SSTV_CAND : 4u;

	for (unsigned m = 0; m < NMODES; m++) {
		uint32_t want = steps(MODES[m].period), p = 0;
		unsigned n = 0;
		if ((MODES[m].sync < 1500u) != (need > 1u))
			continue;
		for (unsigned i = 0; i < u->ncand && i < n0; i++) {
			uint32_t d = t - u->cand[i], k = (d + want / 2u) / want;
			if (k && k <= most && d / k > want - want / 100u && d / k < want + want / 100u) {
				p = d / k;               // the last one is the furthest
				n++;
			}
		}
		if (n >= need) {
			begin(s, &MODES[m], t, need > 1u ? want : p, SSTV_END_NOSTART);   // short pulses are too close for a better period
			period_start(s);
			return;
		}
	}
	for (unsigned i = SSTV_CAND - 1u; i; i--)
		u->cand[i] = u->cand[i - 1u];
	u->cand[0] = t;
	if (u->ncand < SSTV_CAND)
		u->ncand++;
}

static bool alone(Sstv_t *s, unsigned kind, unsigned w, uint32_t now)   // a sync pulse on its own: up, a peak, down. True: 20 ms of 1200 Hz
{
	SstvPulse_t *u = &s->pu[kind];
	unsigned n = PULSE_N[kind], o = (w + SSTV_HIST - n) % SSTV_HIST;
	uint16_t m;
	uint8_t q;

	u->s.re += s->hr[w] - s->hr[o];
	u->s.im += s->hi[w] - s->hi[o];
	u->e += s->he[w];
	u->e -= s->he[o];
	m = (uint16_t)size(u->s, 3);
	q = m < n * M_PULSE ? 0 : share(m * 8u, n, u->e);
	if (s->m)
		u->hot = 0;
	else if (q >= Q_PULSE || u->hot) {
		if (!u->hot) {
			u->pk = 0;
			u->waited = 0;
		}
		if (u->hot < 255u)
			u->hot++;
		if (m > u->pk) {
			u->pk = m;
			u->pk0 = u->m1;
			u->pk1 = 0;
			u->pk_t = now;
			u->waited = 0;
		} else if (u->waited < 255u && ++u->waited == 1u)
			u->pk1 = m;
		if (u->waited == 3u && u->hot < n + 4u && m < u->pk - u->pk / 8u)
			found_pulse(s, u, u->pk_t - n * BLK * ONE + (uint32_t)lean(u->pk0, u->pk, u->pk1, (int32_t)n));
		if (q < Q_PULSE && (!kind || u->waited > 2u))   // a short pulse's peak is over in three blocks
			u->hot = 0;
	}
	u->m1 = m;
	return !kind && q >= Q_PULSE;
}

// The mode whose code the bits after the start bit are, the one that ends before block `end`; 0: none. Each bit is heard in three parts
// of 10 ms: samples lost inside it turn the phase, which spoils a part and not the bit.
static const SstvMode_t *vis(const Sstv_t *s, unsigned end)
{
	int32_t v[8];                        // 256: surely a one, -256: surely a zero

	for (unsigned b = 0; b < 8u; b++) {
		uint64_t one = 0, zero = 0;
		for (unsigned k = 0; k < N30; ) {
			SstvC_t lo = { 0, 0 }, hi = { 0, 0 };
			uint32_t l, h;
			do {
				unsigned j = (end + b * N30 + k) % SSTV_HIST;
				int32_t c = COS6[k % 6u], d = SIN6[k % 6u], r = s->hr[j], i = s->hi[j];
				lo.re += (r * c - i * d) >> 8;   // 1100 Hz
				lo.im += (i * c + r * d) >> 8;
				hi.re += (r * c + i * d) >> 8;   // 1300 Hz
				hi.im += (i * c - r * d) >> 8;
			} while (++k % 6u);
			l = size(lo, 4);
			h = size(hi, 4);
			one += (uint64_t)l * l;
			zero += (uint64_t)h * h;
		}
		v[b] = one + zero ? (int32_t)(((int64_t)one - (int64_t)zero) * 256 / (int64_t)(one + zero)) : 0;
	}
	for (unsigned m = 0; m < NMODES; m++) {
		unsigned wrong = 0, ones = 0;
		int32_t sum = 0;
		for (unsigned b = 0; b < 8u; b++) {
			unsigned bit = b < 7u ? MODES[m].vis >> b & 1u : ones & 1u;   // the last one makes them even
			int32_t x = bit ? v[b] : -v[b];
			ones += bit;
			sum += x;
			if (x < 0)
				wrong += x < -VIS_WEAK ? 2u : 1u;
		}
		if (sum >= VIS_SUM && wrong < 2u)
			return &MODES[m];
	}
	return 0;
}

static void block(Sstv_t *s, uint32_t now)       // 1.667 ms more of 1200 Hz
{
	unsigned w = s->hw, o30 = (w + SSTV_HIST - N30) % SSTV_HIST, st;
	uint16_t m30;

	s->hr[w] = (int16_t)(s->c.re >> 10);
	s->hi[w] = (int16_t)(s->c.im >> 10);
	s->he[w] = s->e >> 6;
	s->s30.re += s->hr[w] - s->hr[o30];
	s->s30.im += s->hi[w] - s->hi[o30];
	s->e30 += s->he[w];
	s->e30 -= s->he[o30];
	s->c.re = s->c.im = 0;
	s->e = 0;
	s->hw = (uint8_t)((w + 1u) % SSTV_HIST);
	m30 = (uint16_t)(size(s->s30, 3));
	s->hs[w] = m30;
	s->hq[w] = share(m30 * 8u, N30, s->e30);
	(void)alone(s, 1, w, now);
	if (alone(s, 0, w, now)) {
		s->tone = true;
		s->tone_n = s->n;
	} else if (s->tone && s->n - s->tone_n > SSTV_RATE / 4u)   // a second without
		s->tone = false;

	// the VIS header: start and stop bits 270 ms apart. The start bit stands alone, so its peak gives the place
	st = (w + SSTV_HIST - VIS_BACK) % SSTV_HIST;
	if (s->v_skip)
		s->v_skip--;
	else if (s->hq[st] >= Q_VIS && s->hq[w] >= Q_VIS && s->hs[st] > s->v_pk) {
		s->v_pk = s->hs[st];
		s->v_wait = 1;
	} else if (s->v_wait && ++s->v_wait > 2u) {
		unsigned pk = (st + SSTV_HIST - 2u) % SSTV_HIST;
		const SstvMode_t *m = vis(s, pk + 1u);
		s->v_wait = 0;
		s->v_pk = 0;
		if (m) {
			int32_t d = lean(s->hs[(pk + SSTV_HIST - 1u) % SSTV_HIST], s->hs[pk], s->hs[(pk + 1u) % SSTV_HIST], N30);
			begin(s, m, now - 2u * BLK * ONE + (uint32_t)d, steps(m->period), 0);
			s->first = 1;
			s->v_skip = 255;             // 425 ms: the stop bit and the first pulse look like the header again
		}
	}
}

/* ---------------------------------------------------------------- the first stage */
static void step(Sstv_t *s)              // four samples summed: 6000 a second
{
	SstvC_t a = { s->i, s->q }, b, c;
	int32_t re, im, r, j, cr, ci;
	uint32_t now, e;
	unsigned k = s->n & (SSTV_DLY - 1u);

	b.re = (a.re + s->a[0].re + s->a[1].re) >> 2;
	b.im = (a.im + s->a[0].im + s->a[1].im) >> 2;
	s->a[1] = s->a[0];
	s->a[0] = a;
#if SSTV_FIR == 2
	re = (b.re + s->b[0].re + s->b[1].re) >> 10;
	im = (b.im + s->b[0].im + s->b[1].im) >> 10;
	s->b[1] = s->b[0];
	s->b[0] = b;
#else
	re = b.re >> 8;
	im = b.im >> 8;
#endif
	now = ++s->n << 16;

	cr = COS60[s->rot];                  // 1200 Hz to 0
	ci = -COS60[s->rot + 15u];
	c.re = re * cr - im * ci;
	c.im = re * ci + im * cr;
	if ((s->rot = (uint8_t)(s->rot + 7u)) >= 60u)
		s->rot = (uint8_t)(s->rot - 60u);
	e = (uint32_t)(re * re) + (uint32_t)(im * im);
	s->c.re += c.re;
	s->c.im += c.im;
	s->e += e;

	r = s->dr[k];                        // the points: behind the pulses by SSTV_DLY
	j = s->di[k];
	s->dr[k] = (int16_t)re;
	s->di[k] = (int16_t)im;
	if (s->m) {
		if (s->seg < 4u)
			picture(s, now - SSTV_DLY * ONE, r * s->pr + j * s->pi, j * s->pr - r * s->pi);
		if (s->m)
			track(s, now, c, e);
	}
	s->pr = r;
	s->pi = j;
	if (++s->nb == BLK) {
		s->nb = 0;
		block(s, now);
	}
}

void SSTV_Feed(Sstv_t *s, const int16_t *x, unsigned n)
{
	while (n--) {
		int32_t v = *x++, u = v - (s->dc >> 8);

		s->sum += v;
		s->i += u * COS240[s->ph];
		s->q += u * COS240[s->ph + 60u]; // -sin: down by 1900 Hz
		s->ph = (uint8_t)(s->ph >= 221u ? s->ph - 221u : s->ph + 19u);   // of 240: the sum would not fit a byte
		if (++s->n4 == 4u) {
			step(s);
			s->dc += (s->sum * 64 - s->dc) >> 8;
			s->n4 = 0;
			s->sum = s->i = s->q = 0;
		}
	}
}

void SSTV_Init(Sstv_t *s, uint16_t width)
{
	uint8_t *b = (uint8_t *)s;

	for (unsigned i = 0; i < sizeof *s; i++)
		b[i] = 0;
	s->w = width;
	s->seg = 4;
}

void SSTV_Stop(Sstv_t *s)
{
	if (s->m)
		finish(s, SSTV_END_LOST);
}

uint8_t SSTV_State(const Sstv_t *s)
{
	return s->m ? SSTV_S_IMAGE : s->tone ? SSTV_S_TONE : SSTV_S_WAIT;
}

uint8_t SSTV_Snr(const Sstv_t *s)        // 10 log10(q / (1 - q)), in 1 dB steps
{
	static const uint8_t AT[] = { 113, 128, 143, 157, 170, 182, 194, 204, 213, 221, 227, 233, 237, 240, 243, 246, 248, 249, 250, 251, 252 };
	uint8_t n = 0;

	if (!s->m)
		return 0;
	while (n < sizeof AT && s->q8 >= AT[n])
		n++;
	return n;
}
