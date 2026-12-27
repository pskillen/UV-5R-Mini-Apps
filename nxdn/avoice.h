// NXDN voice (AMBE+2 3600x2450) to sound, with mbelib (ISC: MBELIB-COPYRIGHT). See avoice.c
#ifndef AVOICE_H
#define AVOICE_H
#include <stdbool.h>
#include <stdint.h>

#define AVOICE_ROOM 4800u                        // bytes: mbelib's three sets of parameters, and the noise
#define AVOICE_BITS 21u                          // a frame: its 49 bits, the 56th 1 if they could not be read, then for bits 24 to 48, which have
                                                 // no protection, 4 bits each: how surely a 1, -7 to 7 (0.6 of a log likelihood a step; 7: sure)
typedef struct { uint8_t pitch, wrong, loud; } AVoiceLast_t;   // of the frames before: the pitch (255: none), wrong bits in
                                                 // 1000 / 2, and the upper four bits of the loudness step

// one frame as received, 36 symbols, 16 a level (+3 is 48): the frame, its errors corrected (amend.c). tab: room; last: kept by the caller,
// { 255, 0, 0 } to begin with
void AVOICE_Mend(const int8_t soft[36], uint8_t bits[AVOICE_BITS], int16_t tab[256], AVoiceLast_t *last);
void AVOICE_Reset(void *room);                   // AVOICE_ROOM bytes, aligned; 0: off
int  AVOICE_Frame(const uint8_t bits[AVOICE_BITS], int16_t out[160]);   // 160 samples at 8 kHz; 0: it was read
#endif
