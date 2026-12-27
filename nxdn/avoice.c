// NXDN voice to sound: a frame's 49 bits (amend.c), by mbelib (ISC: MBELIB-COPYRIGHT) into a spectrum and that into sound.
// AMBE+2 is DVSI's; mbelib's readme notes their patents.
#ifdef __clang__                     // the radio: the processor's float unit, not the library
#pragma clang attribute push (__attribute__((target("arch=r3"))), apply_to = function)
#endif
#include "avoice.h"
#include "mbe_sys.h"
#include "mbelib.h"

typedef struct {
	mbe_parms cur, prev, enh;
	mbe_noise noise;
	mbe_loud  loud;
	uint8_t   lost;                      // frames in a row that could not be read
} AVoice_t;
_Static_assert(sizeof(AVoice_t) <= AVOICE_ROOM, "AVOICE_ROOM too small");

static AVoice_t *s_v;

void AVOICE_Reset(void *room)
{
	s_v = room;
	mbe_useNoise(s_v ? &s_v->noise : 0);
	if (s_v) {
		mbe_initMbeParms(&s_v->cur, &s_v->prev, &s_v->enh);
		s_v->loud.gain = 1;
		s_v->loud.level = 0;
		s_v->loud.n = 0;
		s_v->lost = 0;
	}
}

int AVOICE_Frame(const uint8_t bits[AVOICE_BITS], int16_t out[160])
{
	char d[49];
	float p1[25];
	float x[160];
	AVoice_t *a = s_v;
	int bad;

	if (!a)
		return -1;
	for (unsigned i = 0; i < 49u; i++)
		d[i] = (char)(bits[i >> 3] >> (7u - (i & 7u)) & 1);
	for (unsigned i = 0; i < 25u; i++) {                // how likely each unprotected bit is a 1
		static const float P[8] = { 0.5f, 0.646f, 0.769f, 0.858f, 0.917f, 0.953f, 0.973f, 1.0f };
		unsigned q = bits[8u + (i >> 1)] >> (i & 1u ? 0 : 4) & 15u;
		p1[i] = q < 8u ? P[q] : 1.0f - P[16u - q];
	}
	bad = bits[7] & 1u ? 2 : mbe_decodeAmbe2450Parms(d, p1, &a->cur, &a->prev);
	if (bad == 3 || (bad && a->lost >= 5u)) {            // a tone, or nothing read for 0.1 s: silence
		mbe_initMbeParms(&a->cur, &a->prev, &a->enh);
		for (unsigned i = 0; i < 160u; i++)
			out[i] = 0;
		a->lost = bad == 3 ? 0 : a->lost;
		return bad;
	}
	if (bad) {                                          // the last one again, each time softer
		mbe_useLastMbeParms(&a->cur, &a->enh);
		a->lost++;
		for (int l = 1; l <= a->cur.L; l++)
			a->cur.Ml[l] *= 0.75f;
	} else {
		a->lost = 0;
		mbe_moveMbeParms(&a->cur, &a->prev);
		mbe_spectralAmpEnhance(&a->cur);
	}
	mbe_synthesizeSpeechf(x, &a->cur, &a->enh, 1);
	mbe_moveMbeParms(&a->cur, &a->enh);

	mbe_loudness(&a->loud, x, out);
	return bad;
}
#ifdef __clang__
#pragma clang attribute pop
#endif
