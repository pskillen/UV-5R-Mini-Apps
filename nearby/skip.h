/* Temporary scan exclusions. The scanner reads map/f/n directly, as before.
 * Expiry is serviced outside the hop path. No flash writes and no allocation.
 * Session channel skips use the bitmap; VFO skips and timed channel skips share
 * 10 words (one per channel timer or session VFO, two per timed VFO). A full list
 * refuses a new entry rather than silently restoring one.
 */
#ifndef NEARBY_NB_SKIP_H
#define NEARBY_NB_SKIP_H

#include <stdbool.h>
#include <stdint.h>
#define NEARBY_CHANNELS 100u

#define SKIP_F 10u
typedef struct {
	uint8_t map[NEARBY_CHANNELS / 8u + 1u];
	uint8_t n, timers;          /* use the old bitmap-to-frequency alignment padding */
	uint32_t f[SKIP_F];          /* VFO frequencies at the front; timers at the back */
	uint32_t at;                /* last whole-second service, unsigned millisecond clock */
} ScanSkip_t;

void NB_SKIP_Clear(ScanSkip_t *s, uint32_t now);
void NB_SKIP_Tick(ScanSkip_t *s, uint32_t now);
bool NB_SKIP_Channel(ScanSkip_t *s, unsigned ch, unsigned minutes, uint32_t now);
bool NB_SKIP_Frequency(ScanSkip_t *s, uint32_t freq, unsigned minutes, uint32_t now);

#endif
