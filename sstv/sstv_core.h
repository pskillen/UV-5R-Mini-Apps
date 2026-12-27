// SSTV decoder: samples in, picture rows out. Integers only, no system calls, no divisions in the loop over samples: it compiles
// for the radio and for the PC (tests/sstv_host.c). How it works is in README.md.
#ifndef SSTV_CORE_H
#define SSTV_CORE_H

#include <stdbool.h>
#include <stdint.h>

#define SSTV_RATE   24000u           // samples a second
#define SSTV_W_MAX  320u             // points in a row, at most
#define SSTV_DLY    64u              // the picture runs this many steps behind the sync (a power of two)
#define SSTV_HIST   192u             // blocks kept for the VIS header (320 ms)
#define SSTV_CAND   6u               // sync pulses kept while looking for a picture

// A mode's timing, in 10 us. A period is one sync pulse and what follows it. Two rows of the picture, a pair, are four planes: PD sends
// them in one period, Robot 36 in two.
typedef struct {
	uint8_t  vis, mode;              // the VIS code; SSTV_M_ of sstv_proto.h
	uint16_t pairs;
	uint32_t period, sync;           // sync: the pulse, at the start of the period
	uint32_t lost;                   // so long without a pulse ends the picture
	uint8_t  turns, segs;            // periods a pair, planes a period
	uint8_t  plane[4];               // SSTV_P_ in the order sent
	uint16_t at[4], len[4];          // where each starts, from the start of its pulse, and how long it is; a shorter one has half the points
	uint16_t sep, sep_len;           // a tone that tells the periods of a pair apart: 1500 Hz in the first, 2300 in the second. 0: none
	int8_t   late;                   // steps a pulse seems late, because of what always follows it
} SstvMode_t;

typedef struct { int32_t re, im; } SstvC_t;

typedef struct {                     // looking for sync pulses of one length on their own
	SstvC_t  s;                      // the last blocks, as many as a pulse has
	uint64_t e;
	uint16_t m1, pk, pk0, pk1;       // the size a block ago; the peak and its neighbours
	uint32_t pk_t;
	uint8_t  hot, waited;
	uint32_t cand[SSTV_CAND];        // pulse starts, 16.16 steps, the last first
	uint8_t  ncand;
} SstvPulse_t;

typedef struct {
	// the first stage: mixed with 1900 Hz, four samples to a step (6000 a second)
	int32_t  dc, sum, i, q;
	uint8_t  ph, n4;
	SstvC_t  a[2], b[2];             // the low-pass filter's last inputs
	uint32_t n;                      // steps so far
	// 1200 Hz, in blocks of 10 steps
	uint8_t  rot, nb, hw;            // hw: the next block's place in the history
	SstvC_t  c;
	uint32_t e;
	int16_t  hr[SSTV_HIST], hi[SSTV_HIST];
	uint32_t he[SSTV_HIST];
	uint8_t  hq[SSTV_HIST];          // how much of the last 30 ms was 1200 Hz, of 255
	uint16_t hs[SSTV_HIST];          // and its size
	SstvC_t  s30;
	uint64_t e30;
	SstvPulse_t pu[2];               // 20 ms, and 9 ms
	uint8_t  v_wait;                 // a VIS header's start bit: blocks since the best place so far
	uint8_t  v_skip;                 // blocks in which to look for none
	uint16_t v_pk;
	uint32_t tone_n;                 // when 1200 Hz was last heard
	bool     tone;
	// a picture
	const SstvMode_t *m;             // 0: none
	uint32_t t, p;                   // the next pulse's start and the period, 16.16 steps
	uint32_t line;                   // this period's start
	int16_t  half;                   // steps in half a pulse
	SstvC_t  g[4];                   // around the pulse, half a pulse each: the first ends where it starts
	uint32_t ge;
	uint8_t  first, gn, k, miss, flags;
	uint16_t pair;
	uint8_t  q8;                     // the pulses' quality, smoothed
	// the points
	int16_t  dr[SSTV_DLY], di[SSTV_DLY];
	int32_t  pr, pi;                 // the step before
	SstvC_t  acc;
	uint32_t edge, step;
	uint16_t w, sw, x;               // sw: the points of the plane under way
	uint8_t  seg;                    // the plane of this period, 4: none left
	uint8_t  turn;                   // the period of the pair
	uint8_t  vote;                   // joined late: periods until it is known which of the pair is which
	int16_t  votes;
	bool     in;
	uint8_t  row[SSTV_W_MAX];
} Sstv_t;

void SSTV_Init(Sstv_t *s, uint16_t width);          // width: points a row, up to SSTV_W_MAX
void SSTV_Feed(Sstv_t *s, const int16_t *x, unsigned n);
void SSTV_Stop(Sstv_t *s);                          // ends the picture under way
uint8_t SSTV_State(const Sstv_t *s);                // SSTV_S_ of sstv_proto.h
uint8_t SSTV_Snr(const Sstv_t *s);                  // dB, from the sync pulses; 0 without a picture

// The user of the decoder has these; they are called from SSTV_Feed.
void SSTV_OnStart(const SstvMode_t *m, uint8_t flags);                  // flags: SSTV_END_NOSTART when it joined late
void SSTV_OnPlane(uint16_t pair, uint8_t plane, const uint8_t *p, uint16_t w);
void SSTV_OnEnd(uint16_t pairs, uint8_t flags);

#endif
