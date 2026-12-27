// P25 Phase 1, all four levels, from the demodulated samples of an FM receiver (600 000 a second).
//
// C4FM_Feed: a two-stage moving sum, one of 25 samples kept (24 000 a second, 5 a symbol), into a ring. C4FM_Poll: a low pass, then
// the sync of 24 symbols is looked for by correlation; it gives the timing, the size of a level and the middle, so there is nothing to
// lock: each frame starts with one; in a call, the next is also taken where it is due. A decision-feedback equalizer puts back
// what a cut low end takes. After the published descriptions of TIA-102.BAAA; tests/c4fm_host.py in the firmware checks it.
#include "c4fm.h"

#ifdef __clang__                     // the radio: the processor's float unit (the stock firmware uses it too), not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif

void *memset(void *to, int v, __SIZE_TYPE__ n);
void *memcpy(void *to, const void *from, __SIZE_TYPE__ n);

C4fm_t gC4fm;

#define RING  2048u                  // samples at 24 kHz, 85 ms
#define SPS   5u
#define TAPS  15u
#define HIST  128u                   // filtered samples kept, a power of two; the sync spans 116
#define EQF   2u                     // the equalizer: symbols on each side of the one decided,
#define EQB   3u                     // and how many decided ones it feeds back
#ifndef NOISE
#define NOISE   39u                  // wrong bits of the Golay words, over some frames, a per mille / 4: 156; noise gives 170
#define MISREAD 10u                  // wrong bits of the second to the fourth
#endif

typedef struct {
	volatile int16_t  ring[RING];
	volatile uint32_t in;
	uint32_t out, i1, i2, c1, c2, dec;
	float    raw[TAPS], h[HIST];
	uint32_t n;                      // filtered samples so far
	float    best, b_a, b_m, r1, before, after;
	uint32_t b_at;                   // where the best correlation is
	bool     on;
	uint32_t sym_at;                 // the next symbol's sample
	uint32_t len, i, nb;             // bits of the frame, the next symbol, bits so far
	float    a, m, err, frac;        // frac: the symbols' middle, in samples from sym_at (-1/2 to 1/2)
	float    soft[98];
	float    wf[2 * EQF + 1], wb[EQB], past[EQB];   // the equalizer's weights, and the last decisions
	float    good[2 * EQF + 1 + EQB];             // the weights as they were after the last frame that made sense
	uint8_t  fails;
	uint32_t fly;                    // where the next frame's sync should end, 0: not known
	uint8_t  bits[216];              // data bits of the frame, status symbols taken out
	uint8_t  from[49][4];
	uint16_t nac_old;
	uint8_t  was;                    // the last voice frame's kind
	bool     due;                    // this frame came where a call's next one was due
	uint8_t  unread, wrong;          // NIDs of the call not read in a row; the voice's wrong bits, a per mille / 4 of the Golay words'
	int8_t   y[840];                 // the frame's symbols, 16 a level
	int16_t  tab[256];               // golay_soft's sums
} Rx_t;
_Static_assert(sizeof(Rx_t) <= C4FM_ROOM, "C4FM_ROOM");
static Rx_t *volatile s;

#define MU_SYNC 0.2f                 // how fast the equalizer learns: on a sync, whose symbols are known,
#define MU_DATA 0.005f               // and on its own decisions (ten times slower than until 1.6: in noise they mislead it)
#define K_SYNC 0.2f                  // how fast the levels follow the syncs
#define S_ALONE 0.6f                 // how alike a sync must be: alone,
#define S_EARLY 0.85f                // before the next is due,
#define S_DUE 0.25f                  // and where it is due, to be more than noise
#define UNREAD 2u                    // frames of a call in a row whose NID cannot be read
#define NIDBAD 11u                   // wrong bits an NID may have
// a low pass at 2.6 kHz for 24 kHz, from the middle out
static const float FIR[TAPS / 2u + 1u] = { 0.2238f, 0.2068f, 0.1513f, 0.0795f, 0.0192f, -0.0116f, -0.0147f, -0.0084f };

static const int8_t SYNC[24] = { 3, 3, 3, 3, 3, -3, 3, 3, -3, -3, 3, 3, -3, -3, -3, -3, 3, -3, 3, -3, -3, -3, -3, -3 };

void C4FM_Reset(void *room)
{
	s = 0;
	memset(&gC4fm, 0, sizeof gC4fm);
	if (room) {
		memset(room, 0, sizeof(Rx_t));
		((Rx_t *)room)->wf[EQF] = 1;                    // the equalizer starts by changing nothing
		((Rx_t *)room)->good[EQF] = 1;
	}
	s = room;
}

void C4FM_Feed24(const int16_t *x, uint32_t n)
{
	Rx_t *p = s;

	if (!p)
		return;
	while (n--)
		p->ring[p->in++ & (RING - 1u)] = *x++;
}

void C4FM_Feed(const volatile int32_t *x, uint32_t n)
{
	Rx_t *p = s;
	uint32_t i1, i2, dec, in;

	if (!p)
		return;
	i1 = p->i1;
	i2 = p->i2;
	dec = p->dec;
	in = p->in;
	while (n--) {
		i1 += (uint32_t)*x++;
		i2 += i1;
		if (++dec == 25u) {
			uint32_t d = i2 - p->c1;
			int32_t  e = (int32_t)(d - p->c2) >> 7;
			dec = 0;
			p->c1 = i2;
			p->c2 = d;
			p->ring[in++ & (RING - 1u)] = (int16_t)(e > 32767 ? 32767 : e < -32767 ? -32767 : e);
		}
	}
	p->i1 = i1;
	p->i2 = i2;
	p->dec = dec;
	p->in = in;
}

static float at(uint32_t k) { return s->h[k & (HIST - 1u)]; }

// the sync that would end at sample e: how alike, squared (0..1; also upside down: a is below 0 then), a level's size, the middle
static float sync_at(uint32_t e, float *a, float *m)
{
	float sum = 0, sy = 0, ss = 0, cov, var;

	for (unsigned i = 0; i < 24u; i++) {
		float v = at(e - (23u - i) * SPS);
		sum += v;
		ss += v * v;
		sy += v * (float)SYNC[i];
	}
	// 11 up and 13 down: the sync's mean is -1/4, its variance times 24 is 216 - 1.5
	cov = sy + sum * 0.25f;
	var = ss - sum * sum / 24.0f;
	*a = cov / 214.5f;
	*m = sum / 24.0f + *a * 0.25f;
	if (var <= 0)
		return 0;
	return cov * cov / (var * 214.5f);
}

// BCH (63,16): a NID with its parity
static uint64_t bch(uint32_t v)
{
	const uint64_t G = 06331141367235453ull;
	uint64_t r = (uint64_t)v << 47;

	for (int i = 62; i >= 47; i--)
		if (r >> i & 1u)
			r ^= G << (i - 47);
	return (uint64_t)v << 47 | r;
}

static unsigned ones(uint64_t v)
{
	unsigned n = 0;

	for (; v; v &= v - 1u)
		n++;
	return n;
}

static unsigned bit(unsigned i) { return s->bits[i >> 3] >> (7u - (i & 7u)) & 1u; }

static unsigned get(unsigned i, unsigned n)
{
	unsigned v = 0;

	while (n--)
		v = v << 1 | bit(i++);
	return v;
}

// the nearest NID with this NAC
static unsigned nearest(uint64_t w, unsigned nac, unsigned best, unsigned *v)
{
	static const uint8_t KIND[7] = { P25_HDU, P25_TDU, P25_LDU1, P25_TSDU, P25_LDU2, P25_PDU, P25_TDULC };

	for (unsigned k = 0; k < 7u; k++) {
		unsigned c = nac << 4 | KIND[k], d = ones(w ^ bch(c));
		if (d < best) {
			best = d;
			*v = c;
		}
	}
	return best;
}

static bool nid(void)
{
	uint64_t w = 0;
	unsigned best, v = 0, nac = get(48, 12);

	for (unsigned i = 48; i < 111u; i++)
		w = w << 1 | bit(i);
	best = nearest(w, nac, 99, &v);
	best = nearest(w, s->nac_old, best, &v);          // the one before
	for (unsigned i = 0; best > NIDBAD && i < 12u; i++) // or with one wrong bit in it
		best = nearest(w, nac ^ 1u << i, best, &v);
	if (best > NIDBAD)
		return false;
	gC4fm.nac = s->nac_old = (uint16_t)(v >> 4);
	gC4fm.duid = v & 15u;
	return true;
}

static const float LEVEL[4] = { 1, 3, -1, -3 };      // by dibit

// the rate-1/2 trellis code of a TSBK block, Viterbi with the levels
static bool block(uint8_t out[12])
{
	static const uint8_t CODE[4][4] = { { 0x2, 0xC, 0x1, 0xF }, { 0xE, 0x0, 0xD, 0x3 }, { 0x9, 0x7, 0xA, 0x4 }, { 0x5, 0xB, 0x6, 0x8 } };
	static const uint8_t AT[4] = { 0, 13, 25, 37 };
	float cost[4] = { 0, 1e9f, 1e9f, 1e9f };
	unsigned st, crc = 0;

	for (unsigned i = 0; i < 49u; i++) {
		unsigned p = 2u * (AT[i & 3u] + (i >> 2));
		float nc[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
		for (unsigned o = 0; o < 4u; o++)
			for (unsigned d = 0; d < 4u; d++) {
				unsigned c = CODE[o][d];
				float x = s->soft[p] - LEVEL[c >> 2], y = s->soft[p + 1u] - LEVEL[c & 3u], e = cost[o] + x * x + y * y;
				if (e < nc[d]) {
					nc[d] = e;
					s->from[i][d] = (uint8_t)o;
				}
			}
		for (unsigned d = 0; d < 4u; d++)
			cost[d] = nc[d];
	}
	st = s->from[48][0];
	for (int i = 47; i >= 0; i--) {
		unsigned sh = (3u - ((unsigned)i & 3u)) * 2u;
		out[i >> 2] = (uint8_t)((out[i >> 2] & ~(3u << sh)) | st << sh);
		st = s->from[i][st];
	}
	for (unsigned i = 0; i < 10u; i++) {
		crc ^= (unsigned)out[i] << 8;
		for (int b = 0; b < 8; b++)
			crc = crc & 0x8000u ? crc << 1 ^ 0x1021u : crc << 1;
	}
	return ((crc ^ 0xFFFFu) & 0xFFFFu) == ((unsigned)out[10] << 8 | out[11]);
}

// six bits of ten, Hamming (10,6): one wrong bit put right
static unsigned hex(unsigned w)
{
	static const uint8_t H[10] = { 14, 13, 11, 7, 3, 12, 8, 4, 2, 1 };      // of bit 9 down to bit 0
	unsigned sy = 0;

	for (unsigned i = 0; i < 10u; i++)
		if (w >> (9u - i) & 1u)
			sy ^= H[i];
	for (unsigned i = 0; sy && i < 10u; i++)
		if (H[i] == sy) {
			w ^= 1u << (9u - i);
			break;
		}
	return w >> 4;
}

// ---- the voice frame's code words, read by how sure each symbol was: counting wrong bits puts three in a word right, and a weak
// signal has more ----

// The likeliest word of the Golay code (23,12): v[j] says how much bit j looks like a 1. All 4096 are tried, one data bit changed
// at a time, the sums looked up by six bits.
static uint32_t golay_soft(const int8_t v[23], int16_t tab[256])
{
	uint32_t row[12], w = 0, pick = 0;
	int best = -30000;

	for (unsigned i = 0; i < 12u; i++) {
		uint32_t r = 1u << (i + 11u);
		for (int k = (int)i + 11; k >= 11; k--)
			if (r >> k & 1u)
				r ^= 0xC75u << (k - 11);
		row[i] = r | 1u << (i + 11u);
	}
	for (unsigned t = 0; t < 4u; t++) {
		int16_t *p = tab + 64u * t;
		p[0] = 0;
		for (unsigned i = 0; i < 6u; i++)
			for (unsigned k = 0; k < 1u << i; k++)
				p[k + (1u << i)] = (int16_t)(p[k] + (6u * t + i < 23u ? v[6u * t + i] : 0));
	}
	for (unsigned n = 1;; n++) {
		int sum = tab[w & 63u] + tab[64u + (w >> 6 & 63u)] + tab[128u + (w >> 12 & 63u)] + tab[192u + (w >> 18)];
		if (sum > best) {
			best = sum;
			pick = w;
		}
		if (n == 4096u)
			break;
		w ^= row[__builtin_ctz(n)];
	}
	return pick;
}

// The Hamming code (15,11): of the changes that make a right word of it (one bit, or two), the one of the least sure bits.
static uint32_t hamming_soft(const int8_t v[15])
{
	static const uint8_t H[15] = { 1, 2, 4, 8, 3, 5, 6, 7, 9, 10, 11, 12, 13, 14, 15 };    // what each bit adds to the check, bit 0 first
	uint32_t w = 0, flip = 0;
	unsigned sy = 0;
	int least = 30000;

	for (unsigned i = 0; i < 15u; i++)
		if (v[i] > 0) {
			w |= 1u << i;
			sy ^= H[i];
		}
	for (unsigned i = 0; sy && i < 15u; i++) {
		int a = v[i] < 0 ? -v[i] : v[i];
		if (H[i] == sy && a < least) {
			least = a;
			flip = 1u << i;
		}
		for (unsigned j = 0; j < i; j++) {
			int b = a + (v[j] < 0 ? -v[j] : v[j]);
			if ((H[i] ^ H[j]) == (int)sy && b < least) {
				least = b;
				flip = 1u << i | 1u << j;
			}
		}
	}
	return w ^ flip;
}

// A voice frame's 72 symbols to its 144 bits, the wrong ones put right. The layout is voice.c's: each word takes one bit of a dibit,
// three dibits on, then the other bit of the next. The words after the first are mixed with bits made from the first one's.
static void mend(const int8_t *y, uint8_t out[18])
{
	static const uint8_t RUN[8][6] = { { 0, 23, 1 }, { 69, 1, 0, 0, 22, 0 }, { 66, 2, 0, 1, 21, 1 }, { 64, 3, 0, 1, 20, 0 },
	                                   { 61, 4, 0, 2, 11, 1 }, { 35, 13, 0, 2, 2, 0 }, { 8, 15, 0 }, { 53, 7, 1 } };
	uint8_t at[23], raw[18];
	int8_t v[23];
	uint32_t p = 0;
	unsigned bad = 0, first = 0;

	for (unsigned i = 0; i < 18u; i++)
		raw[i] = out[i] = 0;
	for (unsigned i = 0; i < 72u; i++) {
		unsigned d = y[i] < 0 ? 2u : 0u, m = (unsigned)(y[i] < 0 ? -y[i] : y[i]);
		raw[i >> 2] |= (uint8_t)((d | (m >= 32u)) << (6u - 2u * (i & 3u)));
	}
	for (unsigned c = 0; c < 8u; c++) {
		unsigned len = c < 4u ? 23u : c < 7u ? 15u : 7u, k = len;
		uint32_t mix = 0, w = 0;
		for (unsigned r = 0; r < 6u; r += 3u)
			for (unsigned j = 0, a = RUN[c][r], hi = RUN[c][r + 1u + 1u]; j < RUN[c][r + 1u]; j++, a += 3u, hi ^= 1u) {
				int x = y[a], m = x < 0 ? -x : x, b = hi ? -x : m - 32;
				k--;
				at[k] = (uint8_t)(a * 2u + !hi);
				v[k] = (int8_t)(b > 32 ? 32 : b < -32 ? -32 : b);     // no more sure than an inner level: a click throws a symbol far
			}
		if (c && c < 7u)
			for (unsigned j = len; j-- > 0u;) {
				p = (p * 173u + 13849u) & 0xFFFFu;
				if (p >> 15) {
					mix |= 1u << j;
					v[j] = (int8_t)-v[j];
				}
			}
		if (c < 4u) {
			w = golay_soft(v, s->tab);
			for (unsigned j = 0; j < 23u; j++)
				bad += (v[j] > 0) != (int)(w >> j & 1u);
			if (!c) {
				p = 16u * (w >> 11);
				first = bad;
			}
		} else if (c < 7u)
			w = hamming_soft(v);
		else
			for (unsigned j = 0; j < len; j++)
				w |= (uint32_t)(v[j] > 0) << j;
		w ^= mix;
		for (unsigned j = 0; j < len; j++)
			out[at[j] >> 3] |= (uint8_t)((w >> j & 1u) << (7u - (at[j] & 7u)));
	}
	// Noise alone gives 4 wrong of a word's 23. Then, and when the first word was misread (the others make no sense), the frame goes
	// on as it came: mbelib counts the errors and puts the last frame in its place.
	p = bad * 250u / 92u;
	s->wrong = (uint8_t)(s->wrong ? (s->wrong * 7u + p + 4u) / 8u : p);
	if (s->wrong > NOISE || bad - first > MISREAD)
		memcpy(out, raw, 18);
}

static void ldu(void)
{
	static const uint16_t VOICE[9] = { 112, 256, 440, 624, 808, 992, 1176, 1360, 1536 };
	static const uint16_t WORDS[6] = { 400, 584, 768, 952, 1136, 1320 };
	uint8_t w[24], b[18], o[18];

	gC4fm.ldus++;
	for (unsigned i = 0; i < 24u; i++)
		w[i] = (uint8_t)hex(get(WORDS[i / 4u] + i % 4u * 10u, 10));
	for (unsigned i = 0; i < 18u; i += 3u) {
		unsigned k = i / 3u * 4u, v = (unsigned)w[k] << 18 | (unsigned)w[k + 1u] << 12 | (unsigned)w[k + 2u] << 6 | w[k + 3u];
		o[i] = (uint8_t)(v >> 16);
		o[i + 1u] = (uint8_t)(v >> 8);
		o[i + 2u] = (uint8_t)v;
	}
	if (gC4fm.duid == P25_LDU1)
		C4FM_Lc(o);
	else
		C4FM_Es(o);
	for (unsigned v = 0; v < 9u; v++) {
		mend(s->y + VOICE[v] / 2u, b);
		C4FM_Voice(b);
	}
}

// The equalizer. A transmitter or receiver that cuts the low end (a voice path's high pass: a handheld sending P25 as sound, say)
// leaves each symbol short of what the ones before it should have left behind. That can be put back from the decisions already made
// (decision feedback). The weights learn from every frame's sync, which is known, and from the decisions after it (LMS); on a clean
// signal they stay as they start.
static float sample_at(uint32_t k)       // the filtered signal at symbol time k (and the fraction), in levels
{
	float w = at(k), u = at(s->frac < 0 ? k - 1u : k + 1u);

	return (w + (u - w) * (s->frac < 0 ? -s->frac : s->frac) - s->m) / s->a;
}

static float equalize(uint32_t k, float *x)
{
	float v = 0;

	for (unsigned i = 0; i < 2u * EQF + 1u; i++) {
		x[i] = sample_at(k + i * SPS - EQF * SPS);
		v += s->wf[i] * x[i];
	}
	for (unsigned i = 0; i < EQB; i++)
		v += s->wb[i] * s->past[i];
	return v;
}

static void learn(const float *x, float v, float want, float mu)
{
	float n = 1.0f, g;

	for (unsigned i = 0; i < 2u * EQF + 1u; i++)
		n += x[i] * x[i];
	for (unsigned i = 0; i < EQB; i++)
		n += s->past[i] * s->past[i];
	g = mu * (want - v) / n;               // mu: faster on the sync, whose symbols are sure
	for (unsigned i = 0; i < 2u * EQF + 1u; i++)
		s->wf[i] += g * x[i];
	for (unsigned i = 0; i < EQB; i++)
		s->wb[i] += g * s->past[i];
	for (unsigned i = EQB - 1u; i; i--)
		s->past[i] = s->past[i - 1u];
	s->past[0] = want;
}

// after a frame's NID: keep what was learned if it was a frame, forget it if it was noise; three in a row: from the start
static void keep(bool frame)
{
	if (frame) {
		s->fails = 0;
		memcpy(s->good, s->wf, sizeof s->wf);
		memcpy(s->good + 2u * EQF + 1u, s->wb, sizeof s->wb);
		return;
	}
	if (++s->fails >= 3u) {
		memset(s->good, 0, sizeof s->good);
		s->good[EQF] = 1;
		s->fails = 0;
	}
	memcpy(s->wf, s->good, sizeof s->wf);
	memcpy(s->wb, s->good + 2u * EQF + 1u, sizeof s->wb);
}

static void symbol(uint32_t k)
{
	unsigned d, sh = 6u - (s->nb & 7u);
	float x[2u * EQF + 1u], v, e;

	v = equalize(k, x);
	d = v >= 2.0f ? 1u : v >= 0 ? 0u : v >= -2.0f ? 2u : 3u;
	e = v - LEVEL[d];
	s->err += e < 0 ? -e : e;
	learn(x, v, LEVEL[d], MU_DATA);
	if (s->i++ % 36u == 35u)
		return;                                      // a status symbol
	e = v * 16.0f;
	if (s->nb < 1680u)
		s->y[s->nb >> 1] = (int8_t)(e > 112.0f ? 112 : e < -112.0f ? -112 : (int)e);
	s->bits[s->nb >> 3] = (uint8_t)((s->bits[s->nb >> 3] & ~(3u << sh)) | d << sh);
	s->nb += 2u;
	if (s->nb == 112u) {
		if (nid()) {
			gC4fm.nids++;
			s->unread = 0;
			keep(true);
		} else {
			gC4fm.nid_bad++;
			keep(false);
			if (!s->due || ++s->unread > UNREAD) {       // in a call the two kinds of voice frame take turns: one whose NID
				s->on = false;                       // cannot be read is the other kind
				s->fly = 0;
				return;
			}
			gC4fm.duid = s->was ^ (P25_LDU1 ^ P25_LDU2);
		}
		s->len = gC4fm.duid == P25_LDU1 || gC4fm.duid == P25_LDU2 ? 1680u : gC4fm.duid == P25_TSDU ? 112u + 3u * 196u : 112u;
	} else if (s->nb > 112u && gC4fm.duid == P25_TSDU) {
		unsigned k = (s->nb - 114u) / 2u % 98u;
		s->soft[k] = v;
		if (k == 97u) {
			uint8_t m[12];
			if (block(m)) {
				gC4fm.tsbk_ok++;
				C4FM_Tsbk(m);
				if (m[0] & 0x80u)                    // the last one
					s->len = s->nb;
			} else
				gC4fm.tsbk_bad++;
		}
	}
	if (s->nb >= s->len) {
		gC4fm.eye = s->err / (float)(s->i - 24u);
		s->on = false;
		s->fly = 0;
		if (s->len == 1680u) {
			s->fly = s->sym_at + 25u * SPS;      // voice goes on without a gap: the next sync is due here
			s->was = gC4fm.duid;
			ldu();
		}
	}
}

static void start(uint32_t b_at)         // a frame, its sync ending at b_at
{
	float x[2u * EQF + 1u];

	gC4fm.syncs++;
	s->on = true;
	gC4fm.dev = s->a;
	gC4fm.off = s->m;
	s->err = 0;
	s->len = 9999;
	s->nb = 48;                          // the sync's own bits are not looked at again
	s->i = 24;
	s->sym_at = b_at + SPS;
	for (unsigned i = 0; i < EQB; i++)
		s->past[i] = i < EQF ? (float)SYNC[EQF - 1u - i] : 0;
	for (unsigned i = EQF; i < 24u - EQF; i++)          // learn from the sync: its symbols are known
		learn(x, equalize(b_at - (23u - i) * SPS, x), (float)SYNC[i], MU_SYNC);
	for (unsigned i = 0; i < EQB; i++)
		s->past[i] = (float)SYNC[23u - i];
}

static void sample(int32_t in)
{
	float f, a, m, r;

	for (unsigned i = TAPS - 1u; i; i--)
		s->raw[i] = s->raw[i - 1u];
	s->raw[0] = (float)in;
	f = s->raw[TAPS / 2u] * FIR[0];
	for (unsigned i = 1; i <= TAPS / 2u; i++)
		f += (s->raw[TAPS / 2u - i] + s->raw[TAPS / 2u + i]) * FIR[i];
	s->h[s->n & (HIST - 1u)] = f;
	s->n++;
	if (s->n < HIST)
		return;
	if (s->on) {
		while (s->on && s->sym_at + EQF * SPS + 1u < s->n) {
			symbol(s->sym_at);
			s->sym_at += SPS;
		}
		return;
	}
	r = sync_at(s->n - 1u, &a, &m);
	if (s->best > 0 && s->n - 2u == s->b_at)
		s->after = r;
	// a lone sync may be a poor likeness (a cut low end bends it); one that comes before the next is due must be a good one,
	// or a likeness inside the voice is taken for it and the real one is lost
	if (r > (s->fly && s->n + 2u < s->fly ? S_EARLY : S_ALONE) && r > s->best) {
		s->before = s->r1;
		s->best = r;
		s->b_at = s->n - 1u;
		s->b_a = a;
		s->b_m = m;
	}
	s->r1 = r;
	if (s->best > 0 && s->n - 1u - s->b_at >= 3u) {     // past the peak: the frame
		f = s->before + s->after - 2.0f * s->best;      // the top of the parabola through the three
		s->frac = f < 0 ? 0.5f * (s->before - s->after) / f : 0;
		s->best = 0;
		s->a = s->a != 0 && s->b_a * s->a > 0 ? s->a + K_SYNC * (s->b_a - s->a) : s->b_a;   // follows the syncs slowly: the weights belong to it
		s->m = s->m != 0 ? s->m + K_SYNC * (s->b_m - s->m) : s->b_m;
		s->due = s->fly && s->b_at + 2u >= s->fly && s->b_at <= s->fly + 2u;
		s->fly = 0;
		start(s->b_at);
	} else if (s->fly && !s->best && s->n - 1u == s->fly + 3u) {   // none found where it was due: take it as there
		uint32_t due = s->fly;
		s->fly = 0;
		s->due = sync_at(due, &a, &m) > S_DUE;          // noise is as like the sync as 0.04, seldom 0.2
		start(due);
	}
}

void C4FM_Poll(void)
{
	if (!s)
		return;
	uint32_t to = s->in;                            // what is there now, not what comes meanwhile: a processor too slow for it
	while (s->out != to) {                          // must still come back (it hung until the watchdog restarted the radio)
		if (s->in - s->out > RING) {
			gC4fm.lost += s->in - s->out - RING / 2u;
			to = s->in;
			s->out = to - RING / 2u;
			s->on = false;
		}
		sample(s->ring[s->out++ & (RING - 1u)]);
	}
}

#ifdef __clang__
#pragma clang attribute pop
#endif
