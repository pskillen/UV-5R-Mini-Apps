/* RS-NearRepeater v1 wire types and app-local interfaces; no firmware extension. */
#ifndef APP_NEARBY_H
#define APP_NEARBY_H
#include "app/userapp.h"
#include <stdint.h>
#define NEARBY_MAX 100u
/* reserved[0]: bit7 present; link bits0-1 (0/- 1/L 2/S), nodes bits2-3
 * (0/- 1/A 2/E 3/B), wide bit4, nets bit5. reserved[1] remains zero. */
#define NEARBY_ACTIVITY 0x80u
/* Wire record: explicit little-endian fields, 36 bytes. */
typedef struct {
 uint32_t rx, tx;
 uint16_t rx_tone, tx_tone, score, distance; /* score hundredths; distance 100 m */
 uint8_t flags, bearing;                  /* narrow bit 0; bearing 2 degrees */
 char name[16];
 uint8_t reserved[2];
} NearbyRecord_t;
_Static_assert(sizeof(NearbyRecord_t)==36, "nearby wire record");
typedef struct {
 uint16_t query, minimum;
 uint8_t limit, names, count, received, selected;
 uint8_t max_names;
 bool enabled, connected, ready, active, loading;
 char message[33];
 uint8_t units; /* rev 3 appended field: 0 KM, 1 MI; old prefix unchanged */
 bool saved;
} NearbyInfo_t;
enum { NB_OPEN=1, NB_LIST, NB_REFRESH, NB_LIMIT, NB_MINIMUM, NB_NAMES, NB_SCAN, NB_TUNE, NB_RESTORE, NB_UNITS };
typedef struct {
 uint16_t size, rev;
 const NearbyInfo_t *(*info)(void);
 bool (*read)(unsigned index, NearbyRecord_t *out);
 bool (*action)(unsigned op, unsigned value);
 bool (*badge)(unsigned index, char out[9]);
} NearbyFeature_t;
const NearbyInfo_t *NEARBY_Info(void);
bool NEARBY_Read(unsigned, NearbyRecord_t *);
bool NEARBY_Action(unsigned, unsigned);
void NEARBY_Receive(const uint8_t *, uint16_t);
void NEARBY_Tick(void);
void NEARBY_Start(void);
void NEARBY_Leave(void);
void NEARBY_RadioTick(void);
void NEARBY_RadioKey(KEY_Code_t key);
void NEARBY_RadioDraw(bool full);
bool NEARBY_Badge(unsigned, char [9]);
#endif
