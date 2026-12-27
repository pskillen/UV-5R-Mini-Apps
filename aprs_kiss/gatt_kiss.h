/* Shared definition of the BLE KISS service. */
/* BLE KISS GATT server, the service aprs.fi and Mobilinkd use.
 * https://github.com/hessu/aprs-specs/blob/master/BLE-KISS-API.md
 *
 *   service  00000001-ba2a-46c9-ae49-01b0961f68bb
 *   TX write 00000002-ba2a-46c9-ae49-01b0961f68bb   phone -> radio
 *   RX notify 00000003-ba2a-46c9-ae49-01b0961f68bb  radio -> phone
 *
 * UUIDs are stored little-endian, which is how they go on the air.
 * Known limitation: ATT MTU stays 23 (single 27-byte Link Layer ACL packet per PDU,
 * matching OpenUV BT_Raw without L2CAP TX fragmentation), so each write or notification
 * carries at most 20 KISS bytes. A KISS frame is a byte stream and may span packets.
 */
#ifndef APRS_KISS_GATT_KISS_H
#define APRS_KISS_GATT_KISS_H

#include <stdint.h>

#define KISS_ATT_MTU 23u
#define KISS_ATT_MAX (KISS_ATT_MTU - 3u)

enum {
	KISS_H_GAP = 1,
	KISS_H_NAME_DECL,
	KISS_H_NAME,
	KISS_H_SVC,
	KISS_H_TX_DECL,
	KISS_H_TX,
	KISS_H_RX_DECL,
	KISS_H_RX,
	KISS_H_CCCD,
	KISS_H_LAST = KISS_H_CCCD
};

extern const uint8_t KISS_UUID_SVC[16];
extern const uint8_t KISS_UUID_TX[16];
extern const uint8_t KISS_UUID_RX[16];

typedef struct {
	char    name[13];
	uint8_t name_len;
	uint8_t cccd;                                          /* bit 0: notifications on */
	uint8_t mtu;
} KissGatt;

typedef void (*KissGattWriteFn)(void *user, const uint8_t *data, unsigned n);

void kiss_gatt_init(KissGatt *g, const char *name);

/* One ATT PDU in, one response out. 0 means no response (a command, or nothing to say).
 * Writes to the TX characteristic are handed to on_write. */
int kiss_gatt_att(KissGatt *g, const uint8_t *req, unsigned req_n,
                  uint8_t *rsp, unsigned rsp_max,
                  KissGattWriteFn on_write, void *user);

/* One Handle Value Notification of the RX characteristic. Returns the ATT length,
 * of which the last length-3 bytes were taken from data. 0 if data is empty. */
unsigned kiss_gatt_notify(const uint8_t *data, unsigned n, uint8_t *att, unsigned att_max);

/* L2CAP header in front of an ATT or signalling payload. */
unsigned kiss_l2cap(uint16_t cid, const uint8_t *payload, unsigned n,
                    uint8_t *out, unsigned max);

/* Connectable advertising: flags, the KISS service UUID, and the name UV5RKISS.
 * Exactly 31 bytes, which is the legacy advertising limit. */
unsigned kiss_adv(uint8_t out[31]);

#endif
