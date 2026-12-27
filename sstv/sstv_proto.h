// SSTV link, version 0: what the radio sends to the phone. The page's side is docs/protocol.js; tests/vectors.txt holds both to
// the same bytes. No system calls, no libc: it compiles for the radio and for the PC.
//
// On the wire: FEND | type | data (at most 64 bytes) | CRC, low byte first | FEND, with KISS escapes between the FENDs.
// The CRC is CRC-16/X.25 over type and data, before escaping. Numbers are little endian.
#ifndef SSTV_PROTO_H
#define SSTV_PROTO_H

#include <stdint.h>

// An app's own service, so neither the system's serial link nor an APRS app is taken for it.
#define SSTV_UUID_SERVICE "00000001-9BCF-43B7-8BBB-013DC1A8CA2F"
#define SSTV_UUID_TX      "00000002-9BCF-43B7-8BBB-013DC1A8CA2F"    // the radio notifies
#define SSTV_UUID_RX      "00000003-9BCF-43B7-8BBB-013DC1A8CA2F"    // the phone writes; not used in version 0

#define SSTV_FEND  0xC0u
#define SSTV_FESC  0xDBu
#define SSTV_TFEND 0xDCu
#define SSTV_TFESC 0xDDu

#define SSTV_DATA_MAX 64u                            // a frame's data
#define SSTV_LINE_HDR 6u                             // LINE: id, row (2), plane, x (2)
#define SSTV_LINE_MAX (SSTV_DATA_MAX - SSTV_LINE_HDR) // LINE: bytes of points
#define SSTV_WIRE_MAX (2u * (SSTV_DATA_MAX + 3u) + 2u) // a frame on the wire, every byte escaped

enum { SSTV_T_START = 1, SSTV_T_LINE = 2, SSTV_T_END = 3, SSTV_T_STATUS = 4 };
enum { SSTV_M_UNKNOWN = 0, SSTV_M_PD120 = 1, SSTV_M_PD180 = 2, SSTV_M_ROBOT36 = 3 };
// PD and PACK: row is the line pair. PD: a byte a point; the app sent it up to 1.1. PACK: half a byte a point, and the two colours have
// half the points. Its LINE is the value before the first point, then two points a byte, the low half first: bits 0 to 2 say how far
// from the point before (SSTV_STEPS), bit 3 that it is down; the sum stays within 0 to 255. Every LINE can be read without the others.
enum { SSTV_F_RGB565 = 0, SSTV_F_PD = 1, SSTV_F_PACK = 2 };
#define SSTV_STEPS { 0, 4, 10, 19, 32, 50, 78, 120 }
enum { SSTV_P_Y1 = 0, SSTV_P_RY = 1, SSTV_P_BY = 2, SSTV_P_Y2 = 3 };
enum { SSTV_S_WAIT = 0, SSTV_S_TONE = 1, SSTV_S_IMAGE = 2 };
#define SSTV_END_LOST    1u                          // the picture ended by losing sync
#define SSTV_END_NOSTART 2u                          // its beginning was missed

static inline uint16_t SSTV_Crc(uint16_t crc, uint8_t b)   // from 0xFFFF; the result is inverted at the end
{
	crc ^= b;
	for (int k = 0; k < 8; k++)
		crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
	return crc;
}

static inline unsigned SSTV_Escape(uint8_t *o, uint8_t b)
{
	if (b != SSTV_FEND && b != SSTV_FESC) {
		o[0] = b;
		return 1;
	}
	o[0] = SSTV_FESC;
	o[1] = b == SSTV_FEND ? SSTV_TFEND : SSTV_TFESC;
	return 2;
}

// A frame into out (SSTV_WIRE_MAX bytes): a header and a body, so that points need no copy. Its length, 0: too long.
static inline unsigned SSTV_Frame(uint8_t *out, uint8_t type, const uint8_t *h, unsigned hn, const uint8_t *p, unsigned n)
{
	uint16_t crc = SSTV_Crc(0xFFFFu, type);
	unsigned o = 0;

	if (hn > SSTV_DATA_MAX || n > SSTV_DATA_MAX - hn)
		return 0;
	out[o++] = SSTV_FEND;
	o += SSTV_Escape(out + o, type);
	for (unsigned i = 0; i < hn + n; i++) {
		uint8_t b = i < hn ? h[i] : p[i - hn];
		crc = SSTV_Crc(crc, b);
		o += SSTV_Escape(out + o, b);
	}
	crc = (uint16_t)~crc;
	o += SSTV_Escape(out + o, (uint8_t)crc);
	o += SSTV_Escape(out + o, (uint8_t)(crc >> 8));
	out[o++] = SSTV_FEND;
	return o;
}

static inline unsigned SSTV_Start(uint8_t *out, uint8_t id, uint8_t mode, uint16_t w, uint16_t h, uint8_t format)
{
	const uint8_t d[7] = { id, mode, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8), format };

	return SSTV_Frame(out, SSTV_T_START, d, sizeof d, 0, 0);
}

static inline unsigned SSTV_Line(uint8_t *out, uint8_t id, uint16_t row, uint8_t plane, uint16_t x, const uint8_t *p, unsigned n)
{
	const uint8_t d[SSTV_LINE_HDR] = { id, (uint8_t)row, (uint8_t)(row >> 8), plane, (uint8_t)x, (uint8_t)(x >> 8) };

	return SSTV_Frame(out, SSTV_T_LINE, d, sizeof d, p, n);
}

static inline unsigned SSTV_End(uint8_t *out, uint8_t id, uint16_t rows, uint8_t flags)
{
	const uint8_t d[4] = { id, (uint8_t)rows, (uint8_t)(rows >> 8), flags };

	return SSTV_Frame(out, SSTV_T_END, d, sizeof d, 0, 0);
}

static inline unsigned SSTV_Status(uint8_t *out, uint8_t state, int8_t rssi, uint8_t snr)
{
	const uint8_t d[3] = { state, (uint8_t)rssi, snr };

	return SSTV_Frame(out, SSTV_T_STATUS, d, sizeof d, 0, 0);
}

#endif
