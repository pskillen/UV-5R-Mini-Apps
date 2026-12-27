// NXDN48 (4-level FSK, 2400 symbols a second; NXDN96 at 4800) from 24 000 demodulated samples a second. The layout facts come
// from MMDVMHost (GPL), written anew; the voice is AMBE+2 (avoice.c). See nxdnrx.c.
#ifndef NXDN_H
#define NXDN_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
	uint32_t syncs, lich_ok, lich_bad, sacch_ok, sacch_bad, voice, rcch, rtch, rdch, lost;
	uint8_t  ran, last_lich, msg;                 // RAN from the last good SACCH; the last LICH; the last message type
	uint16_t src, dst;                            // the last voice call's source unit and destination group
	uint32_t calls;                               // complete call messages (all four SACCH parts)
	uint32_t cac_ok, cac_bad, grants, loc;        // control channel: good / bad CAC; call grants; the site's location ID
	uint16_t g_src, g_dst, g_ch, cc1;             // the last grant: from, to, channel number; the control channel's own number
	uint8_t  g_type, cmsg, cipher;                // the last grant's message type; the last CAC message type; the call's cipher (0 none)
	float    dev, mid;                            // the last frame's level size and middle, in samples' units
} Nxdn_t;
extern Nxdn_t gNxdn;
extern bool   gNxdn96;                           // NXDN96: 4800 symbols a second (5 samples a symbol), the same frames
extern bool   gNxdnInvert;                       // the receiver gives the deviation upside down

#define NXDN_ROOM 7560u
void NXDN_Reset(void *room);                      // NXDN_ROOM bytes, aligned; 0: off
void NXDN_Push(const int16_t *x, uint32_t n);     // samples at 24 000 a second
void NXDN_Poll(void);

void NXDN_Voice(const uint8_t *bits);         // the app's: a voice frame, AVOICE_BITS bytes (avoice.h)
void NXDN_Cac(const uint8_t msg[19]);            // the app's: one good CAC message, 147 bits (type first)           // the app's: one AMBE+2 frame, 72 bits as sent (after the frame scrambler)
#endif
