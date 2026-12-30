/* One outbound BLE link. Controller conventions follow UV-5R-Mini-Apps/bitchat/link.cpp.
 * https://meshtastic.org/docs/development/device/client-api/ */
#include "meshtastic.h"

/* GATT UUIDs in Bluetooth byte order. */
static const uint8_t service[] = { 0xfd,0xea,0x73,0xe2,0xca,0x5d,0xa8,0x9f,0x1f,0x46,0xa8,0x15,0x18,0xb2,0xa1,0x6b };
static const uint8_t to_radio[] = { 0xe7,0x01,0x44,0x12,0x66,0x78,0xdd,0xa1,0xad,0x4d,0x9e,0x12,0xd2,0x76,0x5c,0xf7 };
static const uint8_t from_radio[] = { 0x02,0x00,0x12,0xac,0x42,0x02,0x78,0xb8,0xed,0x11,0x93,0x49,0x9e,0xe6,0x55,0x2c };
static const uint8_t from_num[] = { 0x53,0x44,0xe3,0x47,0x75,0xaa,0x70,0xa6,0x66,0x4f,0x00,0xa8,0x8c,0xa1,0x9d,0xed };

static bool same(const uint8_t *a, const uint8_t *b, unsigned n)
{
	for (unsigned i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static unsigned le(const uint8_t *p) { return p[0] | p[1] << 8; }
static void put16(uint8_t *p, unsigned x) { p[0] = (uint8_t)x; p[1] = (uint8_t)(x >> 8); }

static void report(const BT_LeReport_t *r)
{
	if (r->type != BT_ADV_IND && r->type != BT_ADV_SCAN_RSP)
		return;
	uint8_t addr[7] = { r->addr_type };
	for (unsigned i = 1; i <= 6; i++)
		addr[i] = r->addr[6 - i];
	bool match = false;
	char name[12] = {0};
	for (unsigned i = 0; i + 1 < r->len && r->data[i] && i + r->data[i] < r->len; i += r->data[i] + 1) {
		const uint8_t *p = r->data + i;
		if ((p[1] == 6 || p[1] == 7 || p[1] == 0x21) && p[0] >= 17 && same(p + 2, service, 16))
			match = true;
		if (p[1] == 8 || p[1] == 9)
			for (unsigned j = 0; j + 1 < p[0] && j < sizeof name - 1; j++)
				name[j] = p[j+2] >= 32 && p[j+2] <= 126 ? (char)p[j+2] : '?';
	}
	unsigned i = 0;
	while (i < m->nodes && !same(addr, m->node[i].addr, 7))
		i++;
	Node *d = &m->node[i];
	if (i == m->nodes) {
		if (!match || i == NODES)
			return;
		memcpy(d->addr, addr, 7);
		Put(d->name, "Mesh");
		m->nodes++;
		m->dirty = true;
	}
	if (name[0])
		Put(d->name, name);
	d->rssi = r->rssi;
}

enum { FIRST, MORE, UP, DOWN, REJECT, CREDIT };
static void enqueue(unsigned kind, unsigned handle, const uint8_t *p, unsigned n)
{
	Mesh *w = gBtRaw.own;
	uint16_t at = w->head;
	uint8_t h[4] = { (uint8_t)kind, (uint8_t)n, (uint8_t)handle, (uint8_t)(handle >> 8) };
	if (n > 255 || (uint16_t)(at - w->tail) + 4u + n > RING) {
		w->overflow = true;
		return;
	}
	for (unsigned i = 0; i < n + 4; i++)
		w->ring[at++ % RING] = i < 4 ? h[i] : p[i - 4];
	w->head = at;
}

static bool acl(const uint8_t *p, uint16_t n)
{
	if (n >= 4 && le(p + 2) + 4 == n)
		enqueue((p[1] & 0x30) == 0x10 ? MORE : FIRST, le(p) & 4095, p + 4, n - 4);
	return true;
}

static bool event(const uint8_t *p, uint16_t n)
{
	if (n >= 6 && p[0] == 0x3e && p[2] == 1) {
		if (p[3])
			enqueue(REJECT, 0, p, 0);
		else if (n >= 14)
			enqueue(UP, le(p + 4), p + 6, 8);
	} else if (n >= 6 && p[0] == 5)
		enqueue(DOWN, le(p + 3), p, 0);
	else if (n >= 3 && p[0] == 0x13) {
		for (unsigned i = 0; i < p[2] && i * 4 + 7 <= n; i++)
			enqueue(CREDIT, le(p + 3 + 4*i), p + 5 + 4*i, 2);
	} else
		return false;
	return true;
}

void stop_link(void)
{
	if (!m)
		return;
	memset(m->pin, 0, sizeof m->pin);
	m->pin_len = 0;
	if (!m->active)
		return;
	if (m->state == SCAN || m->state == MODE)
		BT_LeScanStop();
	if (m->state == CONNECT)
		ll_hci_create_conn_cancel();
	if (m->connected)
		ll_hci_disconnect(m->handle, 0x13);
	if (m->connected || m->state == CONNECT)
		for (unsigned i = 0; i < 25; i++) {
			BT_LeReport_t unused;
			SYSTEM_WatchdogClear();
			SYSTEM_DelayMs(10);
			(void)BT_LePoll(&unused);
		}
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	gBtRaw.links = 0;
	BT_Raw(false);
	gBtRaw.own = 0;
	gBtRaw.ver = 0;
	m->active = m->connected = false;
}

void fail(const char *reason)
{
	stop_link();
	TEXT_End();
	m->state = FAILED;
	m->note = reason;
	m->dirty = true;
}

void scan(void)
{
	stop_link();
	memset(m, 0, sizeof *m);
	m->state = SCAN;
	m->dirty = true;
	if (!(BT_Caps() & BT_CAP_LE_DATA)) {
		fail("NO BLUETOOTH");
		return;
	}
	gBtRaw.own = m;
	gBtRaw.ver = 1;
	gBtRaw.adv = 0;
	gBtRaw.adv_len = 0;
	gBtRaw.acl = acl;
	gBtRaw.evt = event;
	m->active = true;
	if (!BT_Raw(true) || !BT_LeScanStart(true))
		fail("SCAN FAILED");
}

void connect_node(void)
{
	static const uint8_t how[6] = { 36, 0, 0, 0, 0x90, 1 }; /* 45 ms, 4 s */
	BT_LeScanStop();
	m->state = CONNECT;
	m->activity = gAppsUptimeMs;
	m->dirty = true;
	(void)ll_hci_create_conn(how, m->node[m->selected].addr);
}

/* Queue complete L2CAP frames. The controller takes at most 27 bytes per ACL
 * packet. Limit outstanding fragments to four as BITCHAT does. */
static void pump(void)
{
	while (m->sent < m->txlen && m->credits < 4) {
		uint8_t b[31];
		unsigned n = m->txlen - m->sent;
		if (n > 27)
			n = 27;
		put16(b, m->handle | (m->sent ? 0x1000 : 0));
		put16(b + 2, n);
		memcpy(b + 4, m->tx + m->sent, n);
		m->credits++;
		m->sent += n;
		le_hci_send_acl_packet(b, (uint16_t)(n + 4));
	}
}

static void request(Request req)
{
	uint8_t *b = m->tx + 4;
	unsigned n = 3;
	switch (req) {
	case EXCHANGE: b[0] = 2; put16(b + 1, MTU); break;
	case SERVICE:
		b[0] = 6; put16(b + 1, 1); put16(b + 3, 65535); put16(b + 5, 0x2800);
		memcpy(b + 7, service, 16); n = 23;
		break;
	case CHARS:
		b[0] = 8; put16(b + 1, m->start); put16(b + 3, m->end); put16(b + 5, 0x2803); n = 7;
		break;
	case DESCRIPTORS:
		b[0] = 4; put16(b + 1, m->start); put16(b + 3, m->limit); n = 5;
		break;
	case SUBSCRIBE:
		b[0] = 0x12; put16(b + 1, m->cccd); put16(b + 3, 1); n = 5;
		break;
	case CONFIG:
		m->state = SYNC;
		m->dirty = true;
		m->progress = gAppsUptimeMs;
		/* A new write must differ even on a quick reconnect. Some nodes
		 * suppress repeated ToRadio byte strings. Use a four-byte varint. */
		m->nonce = (uint32_t)Random(1 << 26) | (1u << 26);
		m->packet_id = ((uint32_t)Random(65536) << 16) | (uint32_t)Random(65536);
		b[0] = 0x12; put16(b + 1, m->to); b[3] = 0x18;
		for (unsigned i = 0; i < 4; i++)
			b[4+i] = (uint8_t)(((m->nonce >> (i*7)) & 127) | (i < 3 ? 128 : 0));
		n = 8;
		break;
	case READ:
		m->drain = false;
		m->used = 0;
		b[0] = 0x0a; put16(b + 1, m->from);
		break;
	case BLOB:
		b[0] = 0x0c; put16(b + 1, m->from); put16(b + 3, m->used); n = 5;
		break;
	case SEND:
		b[0] = 0x12; put16(b + 1, m->to); n += write_text(b + 3);
		break;
	default: return;
	}
	if (n > m->mtu) {
		fail("MTU TOO SMALL");
		return;
	}
	put16(m->tx, n);
	put16(m->tx + 2, 4);
	m->sent = 0;
	m->txlen = n + 4;
	m->request = req;
	m->activity = gAppsUptimeMs;
	pump();
}

static void descriptors(void)
{
	if (!m->to || !m->from || !m->num || m->num >= m->limit) {
		fail("MISSING MESH GATT");
		return;
	}
	m->start = m->num + 1;
	request(DESCRIPTORS);
}

static void complete_read(void)
{
	m->request = IDLE;
	if (m->used) {
		m->progress = gAppsUptimeMs;
		m->drain = true;
		read_radio(m->value, m->used);
		memset(m->value, 0, m->used);
	} else
		m->poll = gAppsUptimeMs + (m->state == SYNC ? 250u : 5000u);
}

static void response(const uint8_t *p, unsigned n)
{
	if (!n)
		return;
	if (p[0] == 0x1b && n >= 3 && le(p + 1) == m->num) {
		m->drain = true;
		return;
	}
	if (p[0] == 1 && n == 5 && p[1] == m->tx[4]) {
		if (m->request == CHARS && p[4] == 10)
			descriptors();
		else if (m->request == BLOB && (p[4] == 7 || p[4] == 11))
			complete_read(); /* exact multiple of MTU - 1 */
		else if (p[4] == 5 || p[4] == 15 || p[4] == 8)
			fail("PIN REQUIRED");
		else
			fail("GATT REFUSED");
		return;
	}
	if (m->request == IDLE || p[0] != m->tx[4] + 1)
		return;
	switch (m->request) {
	case EXCHANGE:
		if (n != 3 || le(p + 1) < 23)
			break;
		m->mtu = le(p + 1) > MTU ? MTU : le(p + 1);
		request(SERVICE);
		return;
	case SERVICE:
		if (n < 5 || !le(p + 1) || le(p + 1) >= le(p + 3))
			break;
		m->start = le(p + 1);
		m->limit = m->end = le(p + 3);
		request(CHARS);
		return;
	case CHARS: {
		if (n < 3 || (p[1] != 7 && p[1] != 21) || (n - 2) % p[1])
			break;
		unsigned last = 0;
		for (unsigned i = 2; i < n; i += p[1]) {
			unsigned h = le(p + i), v = le(p + i + 3);
			if (h < m->start || h <= last || v <= h || v > m->end) {
				fail("BAD GATT HANDLES");
				return;
			}
			last = h;
			if (m->num && h > m->num && h <= m->limit)
				m->limit = h - 1;
			if (p[1] != 21)
				continue;
			const uint8_t *uuid = p + i + 5;
			if (same(uuid, to_radio, 16)) m->to = v;
			if (same(uuid, from_radio, 16)) m->from = v;
			if (same(uuid, from_num, 16)) m->num = v;
		}
		if (last >= m->end - 1u)
			descriptors();
		else {
			m->start = last + 1;
			request(CHARS);
		}
		return;
	}
	case DESCRIPTORS: {
		if (n < 3 || (p[1] != 1 && p[1] != 2))
			break;
		unsigned size = p[1] == 1 ? 4 : 18, last = 0;
		if ((n - 2) % size)
			break;
		for (unsigned i = 2; i < n; i += size) {
			last = le(p + i);
			if (last < m->start || last > m->limit)
				break;
			if (size == 4 && le(p + i + 2) == 0x2902) {
				m->cccd = last;
				request(SUBSCRIBE);
				return;
			}
		}
		if (last >= m->start && last < m->limit) {
			m->start = last + 1;
			request(DESCRIPTORS);
		} else
			fail("NO NOTIFY HANDLE");
		return;
	}
	case SUBSCRIBE: request(CONFIG); return;
	case CONFIG:
	case SEND:
		if (m->request == SEND) {
			record_sent();
			m->pending = false;
			m->note = "WROTE TO NODE";
		}
		m->request = IDLE;
		m->drain = true;
		return;
	case READ:
	case BLOB:
		if (n > m->mtu || m->used + n - 1 > sizeof m->value)
			break;
		memcpy(m->value + m->used, p + 1, n - 1);
		m->used += n - 1;
		if (n == m->mtu && m->used < sizeof m->value)
			request(BLOB);
		else
			complete_read();
		return;
	default: return;
	}
	fail("BAD GATT RESPONSE");
}

static void receive(void)
{
	while (m->active && m->tail != m->head) {
		uint16_t at = m->tail;
		unsigned kind = m->ring[at++ % RING], n = m->ring[at++ % RING];
		unsigned h = m->ring[at++ % RING];
		h |= m->ring[at++ % RING] << 8;
		uint8_t meta[8] = {0};
		if (kind >= UP)
			for (unsigned i = 0; i < n && i < sizeof meta; i++)
				meta[i] = m->ring[(at + i) % RING];
		else if (m->connected && h == m->handle) {
			if (kind == FIRST)
				m->received = 0;
			if ((!m->received && kind == MORE) || m->received + n > sizeof m->frame) {
				fail("BAD BLE FRAME");
				return;
			}
			for (unsigned i = 0; i < n; i++)
				m->frame[m->received++] = m->ring[(at + i) % RING];
		}
		m->tail = (uint16_t)(at + n);
		if (kind == UP) {
			if (m->state != CONNECT || meta[0] || !same(meta + 1, m->node[m->selected].addr, 7)) {
				ll_hci_disconnect(h, 0x13);
				continue;
			}
			m->connected = m->dirty = true;
			gBtRaw.links = 1;
			m->handle = h;
			m->mtu = 23;
			if (m->pin_mode) {
				const BleCentralFeature_t *api = BLE_Central();
				m->state = PAIR;
				m->activity = gAppsUptimeMs;
				if (!api || !api->pair(h, UINT32_MAX))
					fail("PAIR FAILED");
			} else {
				m->state = DISCOVER;
				request(EXCHANGE);
			}
		} else if (kind == REJECT && m->state == CONNECT)
			fail("CONNECT FAILED");
		else if (m->connected && h == m->handle) {
			if (kind == DOWN) {
				m->connected = false;
				fail(m->pending ? "SEND UNKNOWN" : "LINK LOST");
			} else if (kind == CREDIT)
				m->credits = le(meta) >= m->credits ? 0 : m->credits - le(meta);
			else if (kind <= MORE && m->received >= 4 && m->received >= le(m->frame) + 4) {
				unsigned len = le(m->frame), cid = le(m->frame + 2);
				m->received = 0;
				if (cid == 4)
					response(m->frame + 4, len);
				else if (cid == 6 && !(m->pin_mode && m->state == PAIR))
					fail("PAIRING REQUESTED");
				else if (cid == 5 && len >= 4 && m->frame[4] == 0x12) {
					/* Decline a connection interval change. Send between frames. */
					m->signal = m->frame[5];
				}
			}
		}
	}
}

void work(void)
{
	if (!m->active)
		return;
	if (m->pin_mode && m->connected) {
		const BleCentralFeature_t *api = BLE_Central();
		int status = api ? api->status(m->handle) : BLE_CENTRAL_UNSUPPORTED;
		if (m->state == PAIR) {
			if (status == BLE_CENTRAL_SECURE) {
				memset(m->pin, 0, sizeof m->pin);
				m->pin_len = 0;
				m->state = DISCOVER;
				m->dirty = true;
				request(EXCHANGE);
			} else if (status == BLE_CENTRAL_FAILED || status == BLE_CENTRAL_UNSUPPORTED || status == BLE_CENTRAL_IDLE) {
				fail("PAIR FAILED");
				return;
			} else {
				if (m->pin_prompt != (status == BLE_CENTRAL_PIN)) {
					m->pin_prompt = status == BLE_CENTRAL_PIN;
					m->dirty = true;
				}
				if (gAppsUptimeMs - m->activity > 60000u) {
					fail("PAIR TIMEOUT");
					return;
				}
			}
		} else if (status != BLE_CENTRAL_SECURE) {
			fail("SECURITY LOST");
			return;
		}
	}
	if (m->overflow) {
		fail("BLE OVERFLOW");
		return;
	}
	receive();
	if (!m->active)
		return;
	if (m->state == SCAN) {
		BT_LeReport_t r;
		while (BT_LePoll(&r))
			report(&r);
		return;
	}
	if ((m->state == CONNECT || m->request != IDLE) && gAppsUptimeMs - m->activity > 10000u) {
		fail(m->pending ? "SEND UNKNOWN" : "BLE TIMEOUT");
		return;
	}
	if (m->state == SYNC && gAppsUptimeMs - m->progress > 15000u) {
		fail("SYNC TIMEOUT");
		return;
	}
	pump();
	if (m->signal && m->sent == m->txlen && m->credits < 4) {
		uint8_t reply[] = { 0,0,10,0, 6,0,5,0, 0x13,m->signal,2,0,1,0 };
		put16(reply, m->handle);
		m->credits++;
		le_hci_send_acl_packet(reply, sizeof reply);
		m->signal = 0;
	}
	if (m->request == IDLE && (m->state == READY || m->state == SYNC)) {
		if (m->pending)
			request(SEND);
		else if (m->drain || (int32_t)(gAppsUptimeMs - m->poll) >= 0)
			request(READ);
	}
}
