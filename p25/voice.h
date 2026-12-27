// P25 Phase 1 voice (IMBE 7200x4400) to sound, with mbelib (ISC: MBELIB-COPYRIGHT). See voice.c
#ifndef VOICE_H
#define VOICE_H
#include <stdint.h>

#define VOICE_ROOM 4800u                         // bytes: mbelib's three sets of parameters, and the noise
void VOICE_Reset(void *room);                    // VOICE_ROOM bytes, aligned; 0: off
int  VOICE_Frame(const uint8_t bits[18], int16_t out[160]);   // one voice frame as sent; 160 samples at 8 kHz; the errors corrected
#endif
