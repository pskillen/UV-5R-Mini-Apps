/* Bluetooth Low Energy service for KISS.
 * Service 00000001-ba2a-46c9-ae49-01b0961f68bb.
 * The phone writes to 00000002 (to the radio) and listens on 00000003 (from the radio).
 * Each notification is at most 20 bytes, so the phone joins a frame that is split up.
 */
#include "gatt_kiss.h"

#include <stddef.h>

void *memcpy(void *to, const void *from, size_t n);

/* 00000001-ba2a-46c9-ae49-01b0961f68bb, then TX ...0002 and RX ...0003. */
const uint8_t KISS_UUID_SVC[16] = {
	0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE,
	0xC9, 0x46, 0x2A, 0xBA, 0x01, 0x00, 0x00, 0x00
};
const uint8_t KISS_UUID_TX[16] = {
	0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE,
	0xC9, 0x46, 0x2A, 0xBA, 0x02, 0x00, 0x00, 0x00
};
const uint8_t KISS_UUID_RX[16] = {
	0xBB, 0x68, 0x1F, 0x96, 0xB0, 0x01, 0x49, 0xAE,
	0xC9, 0x46, 0x2A, 0xBA, 0x03, 0x00, 0x00, 0x00
};

void kiss_gatt_init(KissGatt *g, const char *name)
{
	unsigned n = 0;

	g->cccd = 0;
	g->mtu = KISS_ATT_MTU;
	if (!name)
		name = "";
	while (name[n] && n < 12u) {
		g->name[n] = name[n];
		n++;
	}
	g->name[n] = 0;
	g->name_len = (uint8_t)n;
}

static int err(uint8_t *rsp, unsigned rsp_max, uint8_t op, uint16_t h, uint8_t why)
{
	if (rsp_max < 5u || (op & 0x40u))
		return 0;
	rsp[0] = 0x01;
	rsp[1] = op;
	rsp[2] = (uint8_t)h;
	rsp[3] = (uint8_t)(h >> 8);
	rsp[4] = why;
	return 5;
}

static uint16_t u16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

/* Attribute type: 2 for a 16-bit UUID in *u, or 16 and the bytes in uuid. */
static unsigned attr_type(int h, uint16_t *u, const uint8_t **uuid)
{
	*uuid = 0;
	switch (h) {
	case KISS_H_GAP:
	case KISS_H_SVC:       *u = 0x2800; return 2;
	case KISS_H_NAME_DECL:
	case KISS_H_TX_DECL:
	case KISS_H_RX_DECL:   *u = 0x2803; return 2;
	case KISS_H_NAME:      *u = 0x2A00; return 2;
	case KISS_H_TX:        *uuid = KISS_UUID_TX; return 16;
	case KISS_H_RX:        *uuid = KISS_UUID_RX; return 16;
	case KISS_H_CCCD:      *u = 0x2902; return 2;
	default:               return 0;
	}
}

static unsigned decl(int h, uint8_t *out, unsigned max)
{
	if (h == KISS_H_NAME_DECL) {
		if (max < 5u)
			return 0;
		out[0] = 0x02;
		put16(out + 1, KISS_H_NAME);
		put16(out + 3, 0x2A00);
		return 5;
	}
	if (h != KISS_H_TX_DECL && h != KISS_H_RX_DECL)
		return 0;
	if (max < 19u)
		return 0;
	out[0] = (uint8_t)(h == KISS_H_TX_DECL ? 0x0C : 0x12);   /* TX write + write cmd; RX read + notify */
	put16(out + 1, (uint16_t)(h == KISS_H_TX_DECL ? KISS_H_TX : KISS_H_RX));
	memcpy(out + 3, h == KISS_H_TX_DECL ? KISS_UUID_TX : KISS_UUID_RX, 16);
	return 19;
}

static unsigned value_at(const KissGatt *g, int h, unsigned offset, uint8_t *out, unsigned max)
{
	uint8_t tmp[20];
	unsigned n = 0;

	switch (h) {
	case KISS_H_GAP:
		put16(tmp, 0x1800);
		n = 2;
		break;
	case KISS_H_SVC:
		memcpy(tmp, KISS_UUID_SVC, 16);
		n = 16;
		break;
	case KISS_H_NAME_DECL:
	case KISS_H_TX_DECL:
	case KISS_H_RX_DECL:
		n = decl(h, tmp, sizeof tmp);
		break;
	case KISS_H_NAME:
		n = g->name_len;
		memcpy(tmp, g->name, n);
		break;
	case KISS_H_RX:
		n = 0;
		break;
	case KISS_H_CCCD:
		tmp[0] = (uint8_t)(g->cccd ? 1 : 0);
		tmp[1] = 0;
		n = 2;
		break;
	default:
		return 0xFFFFu;
	}
	if (offset > n)
		return 0xFFFEu;
	n -= offset;
	if (n > max)
		n = max;
	if (n)
		memcpy(out, tmp + offset, n);
	return n;
}

static int read_rsp(const KissGatt *g, uint8_t op, uint16_t h, unsigned offset,
                    uint8_t *rsp, unsigned rsp_max)
{
	unsigned n;
	uint8_t body[20];

	if (!h || h > KISS_H_LAST)
		return err(rsp, rsp_max, op, h, 0x01);
	if (h == KISS_H_TX)
		return err(rsp, rsp_max, op, h, 0x02);
	if (rsp_max < 1u)
		return 0;
	n = value_at(g, (int)h, offset, body, sizeof body);
	if (n == 0xFFFEu)
		return err(rsp, rsp_max, op, h, 0x07);
	if (n == 0xFFFFu)
		return err(rsp, rsp_max, op, h, 0x01);
	if (1u + n > rsp_max)
		n = rsp_max - 1u;
	rsp[0] = (uint8_t)(op + 1u);
	if (n)
		memcpy(rsp + 1, body, n);
	return (int)(1u + n);
}

int kiss_gatt_att(KissGatt *g, const uint8_t *req, unsigned req_n,
                  uint8_t *rsp, unsigned rsp_max,
                  KissGattWriteFn on_write, void *user)
{
	uint8_t op;
	uint16_t a, b;

	if (!g || !req || !req_n)
		return 0;
	op = req[0];
	a = req_n >= 3u ? u16(req + 1) : 0;
	b = req_n >= 5u ? u16(req + 3) : 0;

	if (op == 0x02 && req_n >= 3u) {                       /* exchange MTU */
		if (rsp_max < 3u)
			return 0;
		g->mtu = KISS_ATT_MTU;
		rsp[0] = 0x03;
		put16(rsp + 1, KISS_ATT_MTU);
		return 3;
	}
	if (op == 0x10 && req_n >= 7u) {                       /* read by group type */
		uint16_t type = u16(req + 5);
		if (type != 0x2800 || a > b)
			return err(rsp, rsp_max, op, a, 0x0A);
		if (a <= KISS_H_GAP && b >= KISS_H_GAP) {
			if (rsp_max < 8u)
				return 0;
			rsp[0] = 0x11;
			rsp[1] = 6;
			put16(rsp + 2, KISS_H_GAP);
			put16(rsp + 4, KISS_H_NAME);
			put16(rsp + 6, 0x1800);
			return 8;
		}
		if (a <= KISS_H_SVC && b >= KISS_H_SVC) {
			if (rsp_max < 22u)
				return 0;
			rsp[0] = 0x11;
			rsp[1] = 20;
			put16(rsp + 2, KISS_H_SVC);
			put16(rsp + 4, KISS_H_CCCD);
			memcpy(rsp + 6, KISS_UUID_SVC, 16);
			return 22;
		}
		return err(rsp, rsp_max, op, a, 0x0A);
	}
	if (op == 0x06 && req_n >= 7u) {                       /* find by type value */
		unsigned vlen = req_n - 7u;
		int match = u16(req + 5) == 0x2800 && vlen == 16u;
		unsigned i = 0;
		if (match) {
			while (i < 16u && req[7u + i] == KISS_UUID_SVC[i])
				i++;
			match = i == 16u && a <= KISS_H_SVC && b >= KISS_H_SVC;
		}
		if (!match)
			return err(rsp, rsp_max, op, a, 0x0A);
		if (rsp_max < 5u)
			return 0;
		rsp[0] = 0x07;
		put16(rsp + 1, KISS_H_SVC);
		put16(rsp + 3, KISS_H_CCCD);
		return 5;
	}
	if (op == 0x08 && req_n >= 7u) {                       /* read by type */
		uint16_t type = u16(req + 5);
		int h;
		if (a < 1u || a > b)
			return err(rsp, rsp_max, op, a, 0x0A);
		for (h = a; h <= b && h <= KISS_H_LAST; h++) {
			uint16_t u = 0;
			const uint8_t *uuid = 0;
			unsigned tn = attr_type(h, &u, &uuid);
			if (tn == 2 && u == type)
				break;
		}
		if (h > b || h > KISS_H_LAST)
			return err(rsp, rsp_max, op, a, 0x0A);
		if (type == 0x2803) {
			uint8_t d[19];
			unsigned n = decl(h, d, sizeof d);
			if (!n || rsp_max < 4u + n)
				return err(rsp, rsp_max, op, (uint16_t)h, 0x0A);
			rsp[0] = 0x09;
			rsp[1] = (uint8_t)(2u + n);
			put16(rsp + 2, (uint16_t)h);
			memcpy(rsp + 4, d, n);
			return (int)(4u + n);
		}
		if (type == 0x2902 && h == KISS_H_CCCD) {
			if (rsp_max < 6u)
				return 0;
			rsp[0] = 0x09;
			rsp[1] = 4;
			put16(rsp + 2, KISS_H_CCCD);
			rsp[4] = (uint8_t)(g->cccd ? 1 : 0);
			rsp[5] = 0;
			return 6;
		}
		if (type == 0x2A00 && h == KISS_H_NAME) {
			if (rsp_max < 4u + g->name_len)
				return 0;
			rsp[0] = 0x09;
			rsp[1] = (uint8_t)(2u + g->name_len);
			put16(rsp + 2, KISS_H_NAME);
			if (g->name_len)
				memcpy(rsp + 4, g->name, g->name_len);
			return (int)(4u + g->name_len);
		}
		return err(rsp, rsp_max, op, a, 0x0A);
	}
	if (op == 0x04 && req_n >= 5u) {                       /* find information */
		int h, fmt = 0, count = 0;
		unsigned used = 2;
		if (a < 1u || a > b)
			return err(rsp, rsp_max, op, a, 0x0A);
		for (h = a; h <= b && h <= KISS_H_LAST; h++) {
			uint16_t u = 0;
			const uint8_t *uuid = 0;
			unsigned tn = attr_type(h, &u, &uuid);
			unsigned entry = tn == 16u ? 18u : 4u;
			int this = tn == 16u ? 2 : 1;
			if (!tn)
				continue;
			if (!fmt)
				fmt = this;
			if (this != fmt || used + entry > rsp_max || used + entry > KISS_ATT_MTU)
				break;
			if (fmt == 1) {
				put16(rsp + used, (uint16_t)h);
				put16(rsp + used + 2, u);
			} else {
				put16(rsp + used, (uint16_t)h);
				memcpy(rsp + used + 2, uuid, 16);
			}
			used += entry;
			count++;
			if (fmt == 2)
				break;
		}
		if (!count)
			return err(rsp, rsp_max, op, a, 0x0A);
		rsp[0] = 0x05;
		rsp[1] = (uint8_t)fmt;
		return (int)used;
	}
	if (op == 0x0A && req_n >= 3u)
		return read_rsp(g, op, a, 0, rsp, rsp_max);
	if (op == 0x0C && req_n >= 5u)
		return read_rsp(g, op, a, b, rsp, rsp_max);
	if ((op == 0x12 || op == 0x52) && req_n >= 3u) {
		unsigned vn = req_n - 3u;
		if (a == KISS_H_CCCD && vn >= 2u) {
			g->cccd = (uint8_t)(req[3] & 1u);
		} else if (a == KISS_H_TX) {
			if (on_write && vn)
				on_write(user, req + 3, vn);
		} else if (op == 0x52) {
			return 0;
		} else
			return err(rsp, rsp_max, op, a, 0x03);
		if (op == 0x52)
			return 0;
		if (rsp_max < 1u)
			return 0;
		rsp[0] = 0x13;
		return 1;
	}
	if (op & 0x40u)
		return 0;
	return err(rsp, rsp_max, op, 0, 0x06);
}

unsigned kiss_gatt_notify(const uint8_t *data, unsigned n, uint8_t *att, unsigned att_max)
{
	unsigned room;

	if (!data || !n || att_max < 4u)
		return 0;
	room = att_max - 3u;
	if (room > KISS_ATT_MAX)
		room = KISS_ATT_MAX;
	if (room > n)
		room = n;
	att[0] = 0x1B;
	att[1] = (uint8_t)KISS_H_RX;
	att[2] = (uint8_t)(KISS_H_RX >> 8);
	memcpy(att + 3, data, room);
	return room + 3u;
}

unsigned kiss_l2cap(uint16_t cid, const uint8_t *payload, unsigned n,
                    uint8_t *out, unsigned max)
{
	if (!out || 4u + n > max)
		return 0;
	out[0] = (uint8_t)n;
	out[1] = (uint8_t)(n >> 8);
	out[2] = (uint8_t)cid;
	out[3] = (uint8_t)(cid >> 8);
	if (n && payload)
		memcpy(out + 4, payload, n);
	return 4u + n;
}

unsigned kiss_adv(uint8_t out[31])
{
	static const char name[] = "UV5RKISS";

	out[0] = 2;
	out[1] = 0x01;
	out[2] = 0x06;
	out[3] = 17;
	out[4] = 0x07;
	memcpy(out + 5, KISS_UUID_SVC, 16);
	out[21] = 9;
	out[22] = 0x09;
	memcpy(out + 23, name, 8);
	return 31;
}
