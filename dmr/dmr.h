// DMR (ETSI TS 102 361: two time slots, 4-level FSK at 4800 symbols a second) from 24 000 demodulated samples a second.
// The voice is AMBE+2 (avoice.c). See dmrrx.c.
#ifndef DMR_H
#define DMR_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {                          // one of the two time slots as they come
	bool     on;                      // bursts are coming
	bool     voice;                   // a call's voice is coming
	bool     known;                   // src and dst are this (or the last) call's
	bool     group, enc, emerg;
	uint8_t  slot;                    // 1 or 2 (from the base station's CACH, or a direct-mode sync); 0 not known
	uint32_t src, dst;                // radio IDs, 24 bits; dst a talkgroup when group
	uint32_t calls;                   // up with every new call heard
	char     alias[28];               // the talker's name, as far as it has come ("": none)
} DmrSlot_t;

#define DMR_TEXT 96u
typedef struct {                          // a text message
	uint32_t src, dst;
	bool     group;
	char     text[DMR_TEXT];          // capitals and signs; longer ones cut
} DmrMsg_t;

typedef struct {                          // a voice call granted a channel, on a trunked system's control channel
	uint32_t seq;                     // up with every grant heard (they are repeated)
	uint32_t src, dst;
	uint32_t freq;                    // 10 Hz units when the grant gave it (an absolute channel); else 0
	uint16_t ch;                      // the channel's number (Tier III: logical; Connect Plus: the repeater's)
	uint8_t  slot;                    // 1 or 2
	bool     group, emerg;
} DmrGrant_t;

typedef struct {                          // Capacity Plus: the status every repeater of the site sends in a free slot
	uint32_t seq;
	uint8_t  rest;                    // the logical slot calls are set up on now (1..); slots 1, 2 are the first repeater's
	uint8_t  n;                       // group calls up
	uint8_t  lsn[8], tg[8];           // their logical slot and talkgroup
} DmrCap_t;

enum { DMR_PLAIN, DMR_TIER3, DMR_CAPPLUS, DMR_CONPLUS };

typedef struct {
	uint32_t syncs, vsync, dsync;     // frame syncs found: all, voice, data
	uint32_t st_ok, st_bad;           // slot types of data bursts
	uint32_t emb_ok, emb_bad;         // the middles of voice bursts B..F
	uint32_t lc_ok, lc_bad;           // link control: who calls whom (headers, terminators, and the one spread over a voice call)
	uint32_t csbk_ok, csbk_bad;       // control blocks
	uint32_t voice, lost;             // AMBE+2 frames; samples dropped
	uint8_t  cc;                      // colour code, 0..15; 0xFF not seen yet
	bool     inv, sure;               // the levels come upside down; a checksum has agreed with that
	uint8_t  csbko;                   // the last control block's opcode, and its two addresses
	uint32_t csbk_src, csbk_dst;
	float    dev, mid;                // the last burst's level size and middle, in samples' units
	uint8_t  sys;                     // the kind of trunked system heard (DMR_PLAIN: none)
	uint16_t syscode;                 // Tier III: the system identity code of its control channel
	DmrGrant_t grant;                 // the last grant
	DmrCap_t cap;
	uint32_t msgs, msg_bad, blocks;   // text messages read; data whose checksum failed; data blocks
	DmrSlot_t t[2];
	uint8_t  errs;                    // how noisy the last voice was: percent of its protected bits wrong, plus 1; 0 none yet
} Dmr_t;
extern Dmr_t gDmr;

#define DMR_ROOM 10560u
void DMR_Reset(void *room);                       // DMR_ROOM bytes, aligned; 0: off
void DMR_Push(const int16_t *x, uint32_t n);      // samples at 24 000 a second
void DMR_Poll(void);
const DmrMsg_t *DMR_Msg(unsigned back);           // a message, 0 the newest; 0: there is none

void DMR_Voice(unsigned t, const uint8_t *bits);   // the app's: one AMBE+2 frame of gDmr.t[t], AVOICE_BITS bytes (avoice.h)
#endif
