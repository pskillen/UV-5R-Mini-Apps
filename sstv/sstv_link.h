// The decoder's rows as frames of sstv_proto.h. It has the decoder's SSTV_On... calls; the user of it has SSTV_Out.
#ifndef SSTV_LINK_H
#define SSTV_LINK_H

#include "sstv_core.h"
#include "sstv_proto.h"

#define SSTV_RGB_W 128u              // format 0: the picture on the radio's display
#define SSTV_RGB_H 99u               // PD120's, each row the mean of five. Robot 36 has 96, of two and a half
#define SSTV_PD_W  320u              // format 2, and half of it for the colours
#define SSTV_PACK_MAX (2u * (SSTV_LINE_MAX - 1u))   // points in a LINE of format 2

// A picture of format 0 can be kept, so that its rows go at the link's pace, also after its end: the brightness of every point and the
// colours of every fourth.
#define SSTV_KEEP_Y (SSTV_RGB_W * SSTV_RGB_H)
#define SSTV_KEEP_C (2u * (SSTV_RGB_W / 2u) * ((SSTV_RGB_H + 1u) / 2u))
#define SSTV_ROW_FRAMES ((2u * SSTV_RGB_W + SSTV_LINE_MAX - 1u) / SSTV_LINE_MAX)   // LINEs in a row

typedef struct {                     // a kept picture on its way to the phone
	uint8_t  id, mode, flags;
	bool     ended, begun, done;     // received to its end; START sent; END sent
	uint16_t h, rows, next;          // rows: kept so far. next: the one to send
} SstvPic_t;

typedef struct {
	uint8_t  format, id, mode, flags;
	bool     open;                   // between START and END
	uint16_t w, h, rows;             // rows: sent so far
	uint16_t shown;                  // rows made for the display
	uint8_t  y1[SSTV_RGB_W], ry[SSTV_RGB_W], by[SSTV_RGB_W], y2[SSTV_RGB_W];   // the pair under way
	uint8_t  have;                   // which of them came
	uint8_t  fifths;                 // of a row of the display that a row of the picture is
	uint16_t sy[SSTV_RGB_W], sr[SSTV_RGB_W], sb[SSTV_RGB_W];   // and the rows summed
	uint8_t  n;                      // how many fifths
	uint8_t  rgb[2u * SSTV_RGB_W];   // the last row made, as sent
	uint8_t  *ky, *kc;               // the kept picture; 0: rows are sent as they come
	SstvPic_t pic[2];                // the oldest first. The second is received over it, from the top
	uint8_t  pics;
} SstvLink_t;
extern SstvLink_t *gSstvLink;

void SSTV_LinkInit(SstvLink_t *l, uint8_t format, uint8_t last_id);  // the decoder's width: SSTV_RGB_W or SSTV_PD_W
void SSTV_LinkStart(void);                                           // START again: every 5 s, and when a phone connects
void SSTV_LinkKeep(uint8_t *y, uint8_t *c);                          // SSTV_KEEP_Y and SSTV_KEEP_C bytes; 0, 0: none. Not kept over it: a picture
void SSTV_LinkAgain(void);                                           // a phone connected: the kept picture from its first row
// Sends of the kept picture what fits in `room` frames. idle: all frames given before have reached the phone. True: there is more to send
bool SSTV_LinkSend(unsigned room, bool idle);

void SSTV_Out(uint8_t type, const uint8_t *frame, unsigned n);       // a whole frame to send
void SSTV_OutRow(uint16_t row, const uint8_t *rgb565);               // a row for the display, SSTV_RGB_W points, low byte first

#endif
