/* Shared KISS definitions for aprs_kiss.c and kiss.c. */
/* KISS (AX.25 TNC) codec for the UV-5R Mini APRS bridge.
 * No radio and no Bluetooth in here: the app and the host test both call it.
 *
 * A data frame on the air is the KISS payload plus the CRC-16/X.25 FCS, low byte
 * first, which is what RADIO_SendAfsk sends and what FSKRX_Poll has already
 * removed on receive. Commands use the low nibble; the port nibble is ignored.
 */
#ifndef APRS_KISS_KISS_H
#define APRS_KISS_KISS_H

#include <stdint.h>

#define KISS_FEND  0xC0u
#define KISS_FESC  0xDBu
#define KISS_TFEND 0xDCu
#define KISS_TFESC 0xDDu

#define KISS_DATA     0x00u
#define KISS_TXDELAY  0x01u
#define KISS_P        0x02u
#define KISS_SLOTTIME 0x03u
#define KISS_TXTAIL   0x04u
#define KISS_FULLDUP  0x05u
#define KISS_SETHW    0x06u
#define KISS_RETURN   0x0Fu

/* AX.25 v2.2 allows up to 330 bytes before FCS (10 addresses + 2-byte control + PID + 256-byte info).
 * TX (RADIO_SendAfsk) supports the full 330-byte payload; stock OpenUV RX (FSKRX_Poll / AX25_RxBit)
 * enforces AX25_MIN_FRAME=18 and AX25_MAX_FRAME=256 (16..254 bytes before FCS). */
#define KISS_PAYLOAD_MAX 330u                              /* bytes before the FCS (full AX.25 v2.2) */
#define KISS_PAYLOAD_MIN 15u                               /* two addresses + control (AX.25 S/U frames) */
#define KISS_AIR_MAX     (KISS_PAYLOAD_MAX + 2u)
#define KISS_AIR_SLOTS   4u
#define KISS_ENCODE_MAX  (KISS_PAYLOAD_MAX * 2u + 3u)

/* Radio-to-client extension, opt-in only: a client that writes SetHardware with the 3-byte payload
 * "AGE" gets, before every frame that was cached while nobody was subscribed, one SetHardware frame
 * C0 06 'A' 'G' 'E' <age in seconds, 16 bits big endian, capped at 65535> C0. The age is how long ago
 * the following data frame was heard. When the cache is empty (at once, if nothing was cached) the
 * client gets one C0 06 'E' 'N' 'D' C0 per subscription. Live frames heard while it stays connected
 * come after that without an AGE frame. Clients that never ask (aprs.fi, Radio Messenger, RadioMail) never see either. */
#define KISS_AGE_LEN 5u

/* Telemetry (1.92), opt-in the same way: a client that writes SetHardware "TEL" gets one frame at once and then one
 * every 30 s while it stays subscribed:
 *   C0 06 'T' 'E' 'L' <battery mV, 16 bits> <battery percent 0..100> <RSSI now, raw 16 bits>
 *                     <RSSI of the last frame heard, raw 16 bits, 0 = none yet> <seconds since that frame, 16 bits> C0
 * All 16-bit values big endian, then KISS-escaped. Raw RSSI is the radio's own: dBm = raw / 2 - 160. Writing "TEL"
 * again asks for a frame at once. Clients that never ask (aprs.fi, Radio Messenger, RadioMail, older watch apps) never see it. */
#define KISS_TEL_LEN 12u

typedef struct {
	uint16_t txdelay_ms;
	uint8_t  persist;
	uint16_t slot_ms;
	uint16_t txtail_ms;                                /* remembered; the radio's tail is fixed */
	uint8_t  fullduplex;
	uint16_t accepted;
	uint16_t drops;
	uint16_t ignored;                                  /* SetHardware, Return, anything else */
	uint8_t  in, got, esc, over, bad;
	uint8_t  cmd, param;
	uint8_t  hw[4];                                    /* first bytes of a SetHardware payload */
	uint8_t  age;                                      /* 1: the client asked for AGE frames (SetHardware "AGE") */
	uint8_t  tel;                                      /* 1: the client asked for TEL frames (SetHardware "TEL") */
	uint8_t  tel_ask;                                  /* 1: a TEL frame is due at once */
	uint16_t n;
	uint8_t  buf[KISS_AIR_MAX];                        /* payload + 2-byte FCS appended in finish() */
	uint8_t  qh, qn;
	uint16_t qlen[KISS_AIR_SLOTS];
	uint8_t  q[KISS_AIR_SLOTS][KISS_AIR_MAX];
} Kiss;

void     kiss_init(Kiss *k);
void     kiss_parser_reset(Kiss *k);
uint16_t kiss_fcs(const uint8_t *p, unsigned n);
/* Bytes from the phone. Newly queued air frames (payload + FCS) are counted. */
unsigned kiss_write(Kiss *k, const uint8_t *p, unsigned n);
int      kiss_pending(const Kiss *k);
/* Queue one air frame (payload + FCS), for frames this app builds itself. 0 if the queue is full. */
int      kiss_queue(Kiss *k, const uint8_t *frame, unsigned n);
/* One queued air frame, including FCS. 0 if the queue is empty or max is short. */
unsigned kiss_take(Kiss *k, uint8_t *out, unsigned max);
/* One KISS data frame around an FCS-less AX.25 frame. 0 if it does not fit. */
unsigned kiss_encode(const uint8_t *frame, unsigned n, uint8_t *out, unsigned max);
/* One KISS frame with any command byte (port 0). 0 if it does not fit. */
unsigned kiss_encode_cmd(uint8_t cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned max);
/* The AGE frame described above, for a frame heard age_s seconds ago. 0 if it does not fit. */
unsigned kiss_encode_age(uint32_t age_s, uint8_t *out, unsigned max);
/* The END frame described above. 0 if it does not fit. */
unsigned kiss_encode_end(uint8_t *out, unsigned max);
/* The TEL frame described above. 0 if it does not fit. */
unsigned kiss_encode_tel(uint16_t mv, uint8_t pct, uint16_t rssi, uint16_t rssi_last, uint32_t last_s,
                         uint8_t *out, unsigned max);
/* Flags before the frame. 1 flag is 8 bits at 1200 bit/s, about 6.7 ms. */
unsigned kiss_preamble_flags(uint16_t txdelay_ms);
/* 1: key the transmitter. roll is 0..255. *next is the following CSMA check. */
int      kiss_csma(const Kiss *k, int carrier, uint32_t now, uint32_t start,
                   uint32_t *next, int roll);

#endif
