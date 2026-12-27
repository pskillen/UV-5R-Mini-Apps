// The voice frames of AMBE+2 as sent (3600 bit/s) to the voice coder's 49 bits. A frame's 36 dibits hold four words by the layout DSD
// uses (ISC): two protected by a Golay code, two not. They are read by how sure each symbol was, which finds the right word in
// noise where counting wrong bits (three a word at most) does not.
#include "avoice.h"

#ifndef PITCH_COST
#define PITCH_COST 3                     // what a pitch step (1.5 %) from the last frame costs, 16 a level
#endif
#define SILENCE_COST 24
#ifndef LEAD_BAD
#define LEAD_BAD 1                       // a word is given up only if another fits as well: the likeliest of a doubtful one is still
#endif                                   // worth more than the last frame again (words lost at a noise of 1.1 levels: 5 %, not 22)

static const uint8_t W[36] = { 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2, 0, 2 };
static const uint8_t X[36] = { 23, 10, 22, 9, 21, 8, 20, 7, 19, 6, 18, 5, 17, 4, 16, 3, 15, 2, 14, 1, 13, 0, 12, 10, 11, 9, 10, 8, 9, 7, 8, 6, 7, 5, 6, 4 };
static const uint8_t Y[36] = { 0, 2, 0, 2, 0, 2, 0, 2, 0, 3, 0, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3, 1, 3 };
static const uint8_t Z[36] = { 5, 3, 4, 2, 3, 1, 2, 0, 1, 13, 0, 12, 22, 11, 21, 10, 20, 9, 19, 8, 18, 7, 17, 6, 16, 5, 15, 4, 14, 3, 13, 2, 12, 1, 11, 0 };

// How much rarer a step of the pitch's upper bits, and of the loudness', is from one frame to the next than none (ln, tenths;
// computer speech and a real call were alike)
static const uint8_t PITCH[4] = { 0, 21, 32, 41 }, LOUD[6] = { 0, 12, 20, 25, 31, 37 };

// The likeliest word of the Golay code (23,12), with its parity bit below it if parity: v[j] says how much bit j looks like a 1.
// All 4096 are tried, one data bit changed at a time, the sums looked up by six bits. *lead: how far ahead of the next best.
static uint32_t golay_soft(const int8_t v[24], bool parity, const AVoiceLast_t *last, int16_t tab[256], int *lead)
{
	uint32_t row[12], w = 0, pick = 0;
	int best = -30000, next = -30000;

	for (unsigned i = 0; i < 12u; i++) {
		uint32_t r = 1u << (i + 11u);
		for (int k = (int)i + 11; k >= 11; k--)
			if (r >> k & 1u)
				r ^= 0xC75u << (k - 11);
		r |= 1u << (i + 11u);                        // 23 bits: the data above, the 11 check bits below
		row[i] = r << 1 | (parity ? (uint32_t)(__builtin_popcount(r) & 1) : 0u);
	}
	for (unsigned t = 0; t < 4u; t++) {
		int16_t *p = tab + 64u * t;
		p[0] = 0;
		for (unsigned i = 0; i < 6u; i++)
			for (unsigned k = 0; k < 1u << i; k++)
				p[k + (1u << i)] = (int16_t)(p[k] + v[6u * t + i]);
	}
	if (last) {                                          // the first word: what speech does, too
		int sd = 40 + last->wrong, k = 8 * sd * sd;       // a likelihood of 1 (ln) in v's measure is 8 noise^2; k: times 10000
		for (int i = 0; i < 64; i++) {
			int u = i >> 2, l = i & 15, p = 0, g = 0;
			if (last->pitch < 120u && u < 15) {            // bits 18 to 23: the pitch, and two of the voicing
				int d = u - (last->pitch >> 3);
				d = d < 0 ? -d : d;
				p = PITCH[d > 3 ? 3 : d];
			}
			if (last->pitch < 255u) {                      // bits 12 to 17: the voicing's other two, and the loudness
				int d = l - last->loud;
				d = d < 0 ? -d : d;
				g = LOUD[d > 5 ? 5 : d];
			}
			tab[192 + i] = (int16_t)(tab[192 + i] - p * k / 100000);
			tab[128 + i] = (int16_t)(tab[128 + i] - g * k / 100000);
		}
	}
	for (unsigned n = 1;; n++) {
		int s = tab[w & 63u] + tab[64u + (w >> 6 & 63u)] + tab[128u + (w >> 12 & 63u)] + tab[192u + (w >> 18)];
		if (s > best) {
			next = best;
			best = s;
			pick = w;
		} else if (s > next)
			next = s;
		if (n == 4096u)
			break;
		w ^= row[__builtin_ctz(n)];
	}
	*lead = best - next;
	return pick;
}

void AVOICE_Mend(const int8_t soft[36], uint8_t bits[AVOICE_BITS], int16_t tab[256], AVoiceLast_t *last)
{
	int8_t v[4][24] = { { 0 } };
	uint32_t w[2], r;
	int lead0, lead1, b0, ones = 0, scale, sd;

	for (unsigned i = 0; i < 36u; i++) {
		int x = soft[i], m = x < 0 ? -x : x;             // 16 a level: +3 is 01, +1 00, -1 10, -3 11
		int hi = -x, lo = m - 32;
		v[W[i]][X[i]] = (int8_t)(hi > 32 ? 32 : hi < -32 ? -32 : hi);   // no more sure than an inner level: a click in the
		v[Y[i]][Z[i]] = (int8_t)(lo > 24 ? 24 : lo);                 // noise throws a symbol far out
	}
	w[0] = golay_soft(v[0], true, last, tab, &lead0);
	r = 16u * (w[0] >> 12);                              // the second word was mixed with bits made from the first one's
	for (unsigned j = 23; j-- > 0u;) {
		r = (r * 173u + 13849u) & 0xFFFFu;
		if (r >> 15)
			v[1][j] = (int8_t)-v[1][j];
	}
	for (unsigned j = 23; j; j--)                       // its 23 bits one up, as the first's
		v[1][j] = v[1][j - 1u];
	v[1][0] = 0;
	w[1] = golay_soft(v[1], false, 0, tab, &lead1) >> 1;
	// How noisy it is: the wrong bits of the two words (47), over some frames. A bit's likelihood is 2 v / noise^2, and noise
	// of 0.6, 0.8 and 1 level gives 3.6, 7.8 and 11.9 % wrong bits.
	for (unsigned j = 0; j < 24u; j++)
		ones += (v[0][j] > 0) != (int)(w[0] >> j & 1u);
	for (unsigned j = 1; j < 24u; j++)
		ones += (v[1][j] > 0) != (int)(w[1] >> (j - 1u) & 1u);
	ones = ones * 500 / 47;
	last->wrong = last->pitch == 255u && !last->wrong ? (uint8_t)(ones > 100 ? 100 : ones) : (uint8_t)((last->wrong * 7 + (ones > 100 ? 100 : ones) + 4) / 8);
	sd = 40 + last->wrong;                               // hundredths of a level
	scale = 256 * 10000 * 10 / (48 * sd * sd);           // v to steps of 0.6: 2 (v / 16) / noise^2 / 0.6, in 256ths
	// The pitch: its upper four bits are the first word's, its lower three have no protection. A voice's pitch moves little in
	// 20 ms, so of the eight the one is taken that the signal and the pitch before it speak for together.
	// From 120 on it says something else: 124 and 125 silence, below that an erased frame, above it a tone. Silence is by far the
	// commonest, so one doubtful bit does not make one of the others of it (half of a weak call's silent frames went that way).
	b0 = (int)(w[0] >> 20) << 3;
	{
		int best = -30000, pick = 0;
		for (int k = 0; k < 8; k++) {
			int s = (k & 4 ? v[3][11] : 0) + (k & 2 ? v[3][10] : 0) + (k & 1 ? v[3][9] : 0);
			if (b0 == 120)
				s -= (k & 6) == 4 ? 0 : SILENCE_COST;
			else if (last->pitch < 120u) {
				int d = b0 + k - last->pitch;
				d = d < 0 ? -d : d;
				s -= PITCH_COST * (d > 6 ? 6 : d);
			}
			if (s > best) {
				best = s;
				pick = k;
			}
		}
		v[3][11] = pick & 4 ? 1 : -1;
		v[3][10] = pick & 2 ? 1 : -1;
		v[3][9] = pick & 1 ? 1 : -1;
		b0 += pick;
	}
	// the 49 bits in the voice coder's order
	for (unsigned i = 0; i < AVOICE_BITS; i++)
		bits[i] = 0;
	for (unsigned i = 0; i < 49u; i++) {
		unsigned one = i < 12u ? w[0] >> (23u - i) & 1u : i < 24u ? w[1] >> (34u - i) & 1u :
		               i < 35u ? v[2][34u - i] > 0 : v[3][48u - i] > 0;
		bits[i >> 3] |= (uint8_t)(one << (7u - (i & 7u)));
	}
	for (unsigned i = 24; i < 49u; i++) {
		int x = (i < 35u ? v[2][34u - i] : v[3][48u - i]) * scale / 256;
		x = x > 7 ? 7 : x < -7 ? -7 : x;
		bits[8u + ((i - 24u) >> 1)] |= (uint8_t)((x & 15) << (i & 1u ? 0 : 4));
	}
	if (lead0 < LEAD_BAD || lead1 < LEAD_BAD)
		bits[7] |= 1u;
	else {
		last->pitch = (uint8_t)b0;
		last->loud = (uint8_t)(w[0] >> 12 & 15u);
	}
}
