// P25 Phase 1 voice to sound. A voice frame is 72 dibits; its eight code words (four Golay of 23 bits, three Hamming of 15, seven
// bits plain) are laid in it in a zig-zag: each word takes one bit of a dibit, three dibits on, then the other bit of the next.
// The layout is from the published description (TIA-102.BABA), as p25.rs (MIT) writes it; mbelib (ISC) corrects the errors, undoes
// the scrambling and makes the sound.
#include "voice.h"
#include "mbe_sys.h"
#include "mbelib.h"

typedef struct {
	mbe_parms cur, prev, enh;
	mbe_noise noise;
	mbe_loud  loud;
} Voice_t;
_Static_assert(sizeof(Voice_t) <= VOICE_ROOM, "VOICE_ROOM too small");

static Voice_t *s_v;

// for each code word: up to two runs (the dibit it starts at, how many bits, starting on the dibit's high bit)
static const struct { uint8_t at, n, hi; } RUN[8][2] = {
	{ { 0, 23, 1 }, { 0, 0, 0 } }, { { 69, 1, 0 }, { 0, 22, 0 } }, { { 66, 2, 0 }, { 1, 21, 1 } }, { { 64, 3, 0 }, { 1, 20, 0 } },
	{ { 61, 4, 0 }, { 2, 11, 1 } }, { { 35, 13, 0 }, { 2, 2, 0 } }, { { 8, 15, 0 }, { 0, 0, 0 } }, { { 53, 7, 1 }, { 0, 0, 0 } },
};
static const uint8_t LEN[8] = { 23, 23, 23, 23, 15, 15, 15, 7 };

void VOICE_Reset(void *room)
{
	s_v = room;
	mbe_useNoise(s_v ? &s_v->noise : 0);
	if (s_v) {
		mbe_initMbeParms(&s_v->cur, &s_v->prev, &s_v->enh);
		s_v->loud.gain = 1;
		s_v->loud.level = 0;
		s_v->loud.n = 0;
	}
}

int VOICE_Frame(const uint8_t bits[18], int16_t out[160])
{
	char fr[8][23], d[88], es[64];
	float x[160];
	int e1 = 0, e2 = 0;

	if (!s_v)
		return -1;
	for (unsigned w = 0; w < 8u; w++) {
		unsigned k = 0;
		for (unsigned r = 0; r < 2u; r++) {
			unsigned at = RUN[w][r].at, hi = RUN[w][r].hi;
			for (unsigned j = 0; j < RUN[w][r].n; j++) {
				unsigned bit = at * 2u + (hi ? 0u : 1u);
				fr[w][LEN[w] - 1u - k++] = (char)(bits[bit >> 3] >> (7u - (bit & 7u)) & 1u);   // mbelib: the first bit highest
				at += 3u;
				hi = !hi;
			}
		}
	}
	mbe_processImbe7200x4400Framef(x, &e1, &e2, es, fr, d, &s_v->cur, &s_v->prev, &s_v->enh, 1);
	mbe_loudness(&s_v->loud, x, out);
	return e1;
}
