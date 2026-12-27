/* The waterfall owns the map only while it is open. The decoder uses the same
 * RAM the rest of the time. Reinitialise on each switch, even on EXIT. */
#ifndef MORSE_DECODER_H
#define MORSE_DECODER_H

#include "radio/morse.h"

#define COPY_ROWS 5u

typedef struct {
	uint16_t raw[5], base, deviation;
	uint8_t phase, samples, last_step, prev_step, seen;
	uint16_t on, off, peak, amplitude;
	uint16_t pending, gap;
	uint32_t energy;
	bool high;
} RxFilter_t;

typedef struct {
	MorseDec_t morse, sent;
	uint32_t last, up;
	uint16_t gap_dot;
	RxFilter_t rx;
	uint8_t settle, dirty, row, col, wpm;
	uint8_t late, resets;
	uint16_t longest;
	bool running, word, sent_word;
	bool tx[COPY_ROWS];
	char text[COPY_ROWS][22];
} CwCopy_t;

typedef union {
	CwCopy_t copy;
	uint8_t  map[40][64 / 2];
} CwScratch_t;
_Static_assert(sizeof(CwCopy_t) <= sizeof(((CwScratch_t *)0)->map), "decoder must fit in waterfall storage");
extern CwScratch_t cw_scratch;

void COPY_Clear(void);
void COPY_Pause(void);
void COPY_TxMark(uint32_t now, uint16_t dot, bool dah);
void COPY_TxGap(uint32_t now);
void COPY_TxAbort(void);
void COPY_Tick(uint32_t now, uint16_t local_dot, bool down, uint8_t db);
void COPY_Draw(bool full, bool listen, bool local, uint8_t db, uint8_t wpm, bool mode_b,
               bool reverse, bool guide);
void CW_Line(uint8_t y, const char *s, uint16_t color);

#endif
