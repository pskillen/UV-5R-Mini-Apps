/* Store-and-forward cache for heard AX.25 frames.
 *
 * While no BLE client is subscribed, frames the modem hears are kept here in a small RAM ring
 * and handed to the client, oldest first, once it has connected and subscribed. When the ring
 * is full the oldest frames are dropped to make room. An exact copy of a frame already in the
 * ring that arrives within FCACHE_DUPE_MS is dropped (APRS digipeaters repeat the same packet).
 *
 * Each record is: length (2 bytes, little endian), heard time (4 bytes, gAppsUptimeMs, little
 * endian), then the FCS-less AX.25 frame. No radio and no Bluetooth in here: the app and the host
 * test both call it. Nothing survives a power cycle or leaving the mode.
 */
#ifndef APRS_KISS_FCACHE_H
#define APRS_KISS_FCACHE_H

#include <stdint.h>

#define FCACHE_BYTES   2048u                 /* about 25 typical APRS position frames */
#define FCACHE_HDR     6u
#define FCACHE_DUPE_MS 30000u                /* the usual APRS duplicate window */
#define FCACHE_FRAME_MAX 330u                /* KISS_PAYLOAD_MAX: matches TX/KISS max frame size */

typedef struct {
	uint16_t head;                           /* offset of the oldest record */
	uint16_t used;                           /* bytes in use, records are contiguous modulo FCACHE_BYTES */
	uint16_t count;                          /* records in the ring */
	uint16_t dropped;                        /* oldest records dropped for room */
	uint16_t dupes;                          /* exact duplicates not stored */
	uint8_t  buf[FCACHE_BYTES];
} FCache;

void     fcache_init(FCache *c);
/* Store a heard frame. 0: not stored (too long, or a duplicate), 1: stored. */
int      fcache_put(FCache *c, const uint8_t *frame, unsigned n, uint32_t now_ms);
/* The oldest record: copies the frame into out and returns its length, with its heard time in
 * *t_ms. 0 if the ring is empty or max is too short (that record is then dropped). Does not remove it. */
unsigned fcache_peek(FCache *c, uint8_t *out, unsigned max, uint32_t *t_ms);
/* Remove the oldest record. */
void     fcache_pop(FCache *c);

#endif
