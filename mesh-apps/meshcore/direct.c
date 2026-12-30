/* Authenticated Nordic UART central transport for a MeshCore companion. */
#include "meshcore.h"
#include "native_protocol.h"
static const uint8_t service[] = {0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x01,0x00,0x40,0x6e};
static const uint8_t to_radio[] = {0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x02,0x00,0x40,0x6e};
static const uint8_t from_radio[] = {0x9e,0xca,0xdc,0x24,0x0e,0xe5,0xa9,0xe0,0x93,0xf3,0xa3,0xb5,0x03,0x00,0x40,0x6e};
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
		if (p[1] == 8 || p[1] == 9) {
			static const uint8_t prefix[] = "MeshCore-";
			unsigned skip = p[0] > sizeof prefix && same(p + 2, prefix, sizeof prefix - 1) ? sizeof prefix - 1 : 0;
			for (unsigned j = 0; j + skip + 1 < p[0] && j < sizeof name - 1; j++)
				name[j] = p[j+skip+2] >= 32 && p[j+skip+2] <= 126 ? (char)p[j+skip+2] : '?';
		}
	}
	unsigned i = 0;
	while (i < m->nodes && !same(addr, m->device[i].addr, 7))
		i++;
	Node *d = &m->device[i];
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
		w->ble_overflow = true;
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
	} else if (n == 6 && p[0] == 5 && !p[2]) {
		/* Open resets security before forwarding the disconnect event.
		 * Preserve the reason before checking security or reading more ACL. */
		Mesh *w = gBtRaw.own;
		if (w->connected && w->handle == le(p + 3))
			w->down_reason = p[5] ? p[5] : 0xff;
		else
			enqueue(DOWN, le(p + 3), p, 0);
	} else if (n >= 3 && p[0] == 0x13) {
		for (unsigned i = 0; i < p[2] && i * 4 + 7 <= n; i++)
			enqueue(CREDIT, le(p + 3 + 4*i), p + 5 + 4*i, 2);
	} else
		return false;
	return true;
}

void direct_stop(void)
{
	if (!m)
		return;
	memset(m->pin, 0, sizeof m->pin);
	m->pin_len = 0;
	if (!m->active)
		return;
	if (m->state == SCAN )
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

void direct_fail(const char *reason)
{
	direct_stop();
	TEXT_End();
	m->state = FAILED;
	m->note = m->pending ? "SEND UNKNOWN" : reason;
	m->dirty = true;
}

static void begin(const Node *retry)
{
	direct_stop();
	memset(m, 0, retry ? __builtin_offsetof(Mesh, node_key) : sizeof *m);
	m->direct = true;
	m->state = SCAN;
	m->dirty = true;
	if (!(BT_Caps() & BT_CAP_LE_DATA)) {
		direct_fail("NO BLUETOOTH");
		return;
	}
	gBtRaw.own = m;
	gBtRaw.ver = 1;
	gBtRaw.adv = 0;
	gBtRaw.adv_len = 0;
	gBtRaw.acl = acl;
	gBtRaw.evt = event;
	m->active = true;
	if (!BT_Raw(true) || (!retry && !BT_LeScanStart(true)))
		direct_fail("SCAN FAILED");
	else if (retry) {
		m->device[0] = *retry;
		m->nodes = 1;
	}
}

void direct_scan(void)
{
	begin(0);
}

void direct_connect(void)
{
	static const uint8_t how[6] = { 36, 0, 0, 0, 0x90, 1 }; /* 45 ms, 4 s */
	if (m->state == FAILED) {
		Node retry = m->device[m->selected];
		begin(&retry);
		if (!m->active)
			return;
	} else
		BT_LeScanStop();
	m->state = CONNECT;
	m->activity = gAppsUptimeMs;
	m->dirty = true;
	(void)ll_hci_create_conn(how, m->device[m->selected].addr);
}

/* Queue complete L2CAP frames. The controller takes at most 27 bytes per ACL
 * packet. Limit outstanding fragments to four as BITCHAT does. */
static void pump(void)
{
	while (m->txsent < m->txlen && m->credits < 4) {
		uint8_t b[31];
		unsigned n = m->txlen - m->txsent;
		if (n > 27)
			n = 27;
		put16(b, m->handle | (m->txsent ? 0x1000 : 0));
		put16(b + 2, n);
		memcpy(b + 4, m->tx + m->txsent, n);
		m->credits++;
		m->txsent += n;
		le_hci_send_acl_packet(b, (uint16_t)(n + 4));
	}
}


/* One outstanding ATT request and one companion command at a time. */
static void request(Request req)
{
 uint8_t *b = m->tx + 4; unsigned n = 3;
 switch (req) {
 case EXCHANGE: b[0] = 2; put16(b + 1, MTU); break;
 case SERVICE:
  b[0] = 6; put16(b + 1, 1); put16(b + 3, 65535); put16(b + 5, 0x2800);
  memcpy(b + 7, service, 16); n = 23; break;
 case CHARS:
  b[0] = 8; put16(b + 1, m->begin); put16(b + 3, m->end); put16(b + 5, 0x2803); n = 7; break;
 case DESCRIPTORS:
  b[0] = 4; put16(b + 1, m->begin); put16(b + 3, m->limit); n = 5; break;
 case SUBSCRIBE:
  b[0] = 0x12; put16(b + 1, m->cccd); put16(b + 3, 1); n = 5; break;
 case COMMAND: {
  b[0] = 0x12; put16(b + 1, m->to);
  uint8_t *v = b + 3;
  if (m->command == 1) { static const uint8_t start[] = {1,0,0,0,0,0,0,0,'U','V','5','R',' ','M','i','n','i'}; memcpy(v, start, sizeof start); n += sizeof start; }
  else if (m->command == 2 || m->command == 3) {
   char line[14 + TYPED]; unsigned pos = 0;
   if (m->thread >= DIRECT) { line[pos++] = 'D'; memcpy(line + pos, m->peer[m->thread-DIRECT].prefix, 12); pos += 12; }
   else { line[pos++] = 'C'; UI_FormatHex(line + pos, m->thread, 2); pos += 2; }
   Put(line + pos, m->edit);
   unsigned len = mc_outgoing(line, m->clock + (gAppsUptimeMs - m->clock_at) / 1000, v);
   if (!len) { direct_fail("BAD MESSAGE"); return; } n += len;
  } else { v[0] = m->command; n++; }
  m->command_reply = false; m->command_at = gAppsUptimeMs; break;
 }
 default: return;
 }
 if (n > m->mtu || n + 4 > sizeof m->tx) { direct_fail("MTU TOO SMALL"); return; }
 put16(m->tx, n); put16(m->tx + 2, 4); m->txsent = 0; m->txlen = n + 4;
 m->request = req; m->activity = gAppsUptimeMs; pump();
}
static void descriptors(void)
{
 if (!m->to || !m->from || m->from >= m->limit) { direct_fail("MISSING UART GATT"); return; }
 m->begin = m->from + 1; request(DESCRIPTORS);
}
static void contact_frame(const uint8_t *p, unsigned n)
{
 if (n < 136) { direct_fail("SHORT CONTACT"); return; }
 if (p[33] != 1) return;
 static const char digits[] = "0123456789ABCDEF";
 char line[32]; line[0] = 'P';
 for (unsigned i = 0; i < 6; i++) { line[1+i*2] = digits[p[1+i] >> 4]; line[2+i*2] = digits[p[1+i] & 15]; }
 for (unsigned i = 0; i < m->peers; i++) {
  if (same((const uint8_t *)m->peer[i].prefix, (const uint8_t *)line + 1, 12)) { m->peer[i].writable = false; return; }
 }
 if (m->peers >= PEERS) return;
 uint32_t t = (uint32_t)p[132] | (uint32_t)p[133]<<8 | (uint32_t)p[134]<<16 | (uint32_t)p[135]<<24;
 UI_FormatHex(line + 13, t, 8);
 unsigned i = 0; while (i < 9 && p[100+i]) { line[21+i] = p[100+i] >= 32 && p[100+i] <= 126 ? p[100+i] : '?'; i++; }
 if (!i) { memcpy(line + 21, line + 1, 9); i = 9; }
 line[21+i] = 0;
 if (!direct_line(line)) direct_fail("BAD CONTACT");
}
static void notification(const uint8_t *p, unsigned n)
{
 if (!n) return;
 if (p[0] >= 0x80) { if (p[0] == 0x83) m->wake = true; return; }
 /* Inbox replies have distinct opcodes but no request IDs. A late empty
  * reply can arrive before a manual retry's message or vice versa. Keep
  * accounting for every read, even when a send is now in progress. */
 if (m->inbox_due && (p[0] == 7 || p[0] == 8 || p[0] == 10 || p[0] == 16 || p[0] == 17 || p[0] == 27)) {
  char line[251];
  if (mc_message(p, n, line) && !direct_line(line)) { direct_fail("BAD MESSAGE"); return; }
  m->inbox_due--;
  if (m->command == 10) m->command_reply = true;
  if (m->inbox_late) { m->inbox_late = false; m->dirty = true; }
  if (p[0] != 10) m->wake = true;
  return;
 }
 if (!m->command || m->command_reply) return;
 if (m->command == 1 && p[0] == 5 && n >= 58) {
  if (!same(m->node_key, p + 4, 32)) {
   memset(m->msg, 0, sizeof m->msg);
   m->messages = m->next = 0;
   memcpy(m->node_key, p + 4, 32);
  }
  static const char digits[] = "0123456789ABCDEF"; char line[35]; line[0] = 'N';
  for (unsigned i = 0; i < 6; i++) { line[1+i*2] = digits[p[4+i] >> 4]; line[2+i*2] = digits[p[4+i] & 15]; }
  unsigned i = 0; while (i < 21 && 58+i < n && p[58+i]) { line[13+i] = p[58+i] >= 32 && p[58+i] <= 126 ? p[58+i] : '?'; i++; }
  if (!i) { memcpy(line + 13, "MeshCore", 8); i = 8; } line[13+i] = 0;
  if (!direct_line(line)) { direct_fail("BAD NODE INFO"); return; }
  m->next_command = 4; m->command_reply = true;
 } else if (m->command == 4 && p[0] == 2) {
  m->command_at = gAppsUptimeMs;
 } else if (m->command == 4 && p[0] == 3) {
  contact_frame(p, n); m->command_at = gAppsUptimeMs;
 } else if (m->command == 4 && p[0] == 4) {
  m->next_command = 5; m->command_reply = true;
 } else if (m->command == 5 && p[0] == 9 && n >= 5) {
  m->clock = (uint32_t)p[1] | (uint32_t)p[2]<<8 | (uint32_t)p[3]<<16 | (uint32_t)p[4]<<24;
  m->clock_at = gAppsUptimeMs; m->command_reply = true;
  if (!direct_line("R")) direct_fail("BAD SYNC");
 } else if ((m->command == 2 || m->command == 3) && (p[0] == 1 || (m->command == 2 ? p[0] == 6 : p[0] == 0))) {
  if (!direct_line(p[0] == 1 ? "E" : "S")) { direct_fail("BAD SEND"); return; }
  m->command_reply = true; m->next_command = 10;
 } else { direct_fail("BAD NODE REPLY"); }
}
/* Nordic UART does not frame application messages across notifications. A
 * payload at the ATT limit can be complete or the first fragment. Keep it
 * briefly, including while unsolicited message-waiting pushes arrive. */
static void notify_chunk(const uint8_t *p, unsigned n)
{
 if (!n) return;
 /* Current companion contact records have a fixed 148-byte layout. A full
  * record can therefore be delivered immediately, even at the ATT limit. */
 bool contact = m->command == 4 && (m->notify_len ? m->notify_buf[0] == 3 : p[0] == 3);
 if (!m->notify_len && contact && n == 148) { notification(p, n); return; }
 /* While a contact is incomplete, even a lone 0x83 can be its last byte. */
 if (!contact && n == 1 && p[0] == 0x83) { m->wake = true; return; }
 if (!m->notify_len && n < m->mtu - 3u) { notification(p, n); return; }
 if (n > sizeof m->notify_buf - m->notify_len) { direct_fail("FRAME TOO LARGE"); return; }
 memcpy(m->notify_buf + m->notify_len, p, n); m->notify_len += n;
 m->notify_at = gAppsUptimeMs;
 if (contact && m->notify_len > 148) { direct_fail("BAD CONTACT"); return; }
 if ((contact && m->notify_len == 148) || (!contact && n < m->mtu - 3u)) {
  unsigned len = m->notify_len; m->notify_len = 0;
  notification(m->notify_buf, len);
 }
}
static void response(const uint8_t *p, unsigned n)
{
 if (!n) return;
 if (p[0] == 0x1b && n >= 3 && le(p+1) == m->from) { notify_chunk(p+3, n-3); return; }
 if (p[0] == 1 && n == 5 && p[1] == m->tx[4]) {
  if (m->request == CHARS && p[4] == 10) descriptors(); else direct_fail("GATT REFUSED"); return;
 }
 if (m->request == IDLE || p[0] != m->tx[4] + 1) return;
 switch (m->request) {
 case EXCHANGE:
  if (n != 3 || le(p+1) < 150) break;
  m->mtu = le(p+1) > MTU ? MTU : le(p+1); request(SERVICE); return;
 case SERVICE:
  if (n != 5 || !le(p+1) || le(p+1) >= le(p+3)) break;
  m->begin = le(p+1); m->limit = m->end = le(p+3); request(CHARS); return;
 case CHARS: {
  if (n < 3 || (p[1] != 7 && p[1] != 21) || (n-2) % p[1]) break;
  unsigned last = 0;
  for (unsigned i = 2; i < n; i += p[1]) {
   unsigned h = le(p+i), v = le(p+i+3);
   if (h < m->begin || h <= last || v <= h || v > m->end) { direct_fail("BAD GATT HANDLES"); return; }
   last = h; if (m->from && h > m->from && h <= m->limit) m->limit = h-1;
   if (p[1] == 21) { if (same(p+i+5,to_radio,16)) m->to = v; if (same(p+i+5,from_radio,16)) m->from = v; }
  }
  if (last >= m->end-1u) descriptors(); else { m->begin = last+1; request(CHARS); } return;
 }
 case DESCRIPTORS: {
  if (n < 3 || (p[1] != 1 && p[1] != 2)) break;
  unsigned size = p[1] == 1 ? 4 : 18, last = 0;
  if ((n-2)%size) break;
  for (unsigned i = 2; i < n; i += size) {
   last = le(p+i); if (last < m->begin || last > m->limit) break;
   if (size == 4 && le(p+i+2) == 0x2902) { m->cccd = last; request(SUBSCRIBE); return; }
  }
  if (last >= m->begin && last < m->limit) { m->begin = last+1; request(DESCRIPTORS); } else direct_fail("NO NOTIFY HANDLE"); return;
 }
 case SUBSCRIBE: m->request = IDLE; m->state = WAIT; m->next_command = 1; return;
 case COMMAND: m->request = IDLE; return;
 default: return;
 }
 direct_fail("BAD GATT RESPONSE");
}
static void receive_ble(void)
{
 while (m->active && m->tail != m->head) {
  uint16_t at = m->tail; unsigned kind = m->ring[at++ % RING], n = m->ring[at++ % RING];
  unsigned h = m->ring[at++ % RING]; h |= m->ring[at++ % RING] << 8;
  uint8_t meta[8] = {0};
  if (kind >= UP) { for (unsigned i = 0; i < n && i < sizeof meta; i++) meta[i] = m->ring[(at+i)%RING]; }
  else if (m->connected && h == m->handle) {
   if (kind == FIRST) m->received = 0;
   if ((!m->received && kind == MORE) || m->received+n > sizeof m->frame) { direct_fail("BAD BLE FRAME"); return; }
   for (unsigned i = 0; i < n; i++) m->frame[m->received++] = m->ring[(at+i)%RING];
  }
  m->tail = (uint16_t)(at+n);
  if (kind == UP) {
   if (m->state != CONNECT || meta[0] || !same(meta+1, m->device[m->selected].addr, 7)) { ll_hci_disconnect(h, 0x13); continue; }
   m->connected = m->dirty = true; gBtRaw.links = 1; m->handle = h; m->mtu = 23;
   m->state = PAIR; m->activity = gAppsUptimeMs;
   const BleCentralFeature_t *api = BLE_Central();
   if (!api || !api->pair(h, UINT32_MAX)) { direct_fail("PAIR FAILED"); return; }
  } else if (kind == REJECT && m->state == CONNECT) { direct_fail("CONNECT FAILED"); return; }
  else if (m->connected && h == m->handle) {
   if (kind == DOWN) { m->connected = false; direct_fail(m->pending ? "SEND UNKNOWN" : "LINK LOST"); return; }
   if (kind == CREDIT) m->credits = le(meta) >= m->credits ? 0 : m->credits - le(meta);
   else if (kind <= MORE && m->received >= 4 && m->received >= le(m->frame)+4) {
    unsigned len = le(m->frame), cid = le(m->frame+2);
    if (m->received != len+4) { direct_fail("BAD BLE FRAME"); return; }
    m->received = 0;
    if (cid == 4) {
     const BleCentralFeature_t *api = BLE_Central();
     if (m->state == PAIR || !api || api->status(m->handle) != BLE_CENTRAL_SECURE) { direct_fail("SECURITY LOST"); return; }
     response(m->frame+4, len);
    } else if (cid == 5 && len >= 4 && m->frame[4] == 0x12) m->signal = m->frame[5];
   }
  }
 }
}
void direct_work(void)
{
 if (!m->active) return;
 if (m->connected) {
  if (m->down_reason) {
   m->connected = false;
   direct_fail(m->down_reason == 8 ? "LINK TIMEOUT" : "LINK LOST");
   return;
  }
  const BleCentralFeature_t *api = BLE_Central(); int status = api ? api->status(m->handle) : BLE_CENTRAL_UNSUPPORTED;
  if (m->state == PAIR) {
   if (status == BLE_CENTRAL_SECURE) {
    memset(m->pin, 0, sizeof m->pin); m->pin_len = 0; m->state = DISCOVER; m->dirty = true; request(EXCHANGE);
   } else if (status == BLE_CENTRAL_FAILED || status == BLE_CENTRAL_UNSUPPORTED || status == BLE_CENTRAL_IDLE) { direct_fail("PAIR FAILED"); return; }
   else if (gAppsUptimeMs - m->activity > 60000u) { direct_fail("PAIR TIMEOUT"); return; }
   else if (m->pin_prompt != (status == BLE_CENTRAL_PIN)) {
    m->pin_prompt = status == BLE_CENTRAL_PIN;
    m->dirty = true;
   }
  } else if (status != BLE_CENTRAL_SECURE) { direct_fail("SECURITY LOST"); return; }
 }
 if (m->ble_overflow) { direct_fail("BLE OVERFLOW"); return; }
 receive_ble(); if (!m->active) return;
 if (m->notify_len && gAppsUptimeMs - m->notify_at >= 200u) {
  if (m->command == 4 && m->notify_buf[0] == 3) { direct_fail("SHORT CONTACT"); return; }
  unsigned len = m->notify_len; m->notify_len = 0;
  notification(m->notify_buf, len);
  if (!m->active) return;
 }
 if (m->state == SCAN) { BT_LeReport_t r; while (BT_LePoll(&r)) report(&r); return; }
 if ((m->state == CONNECT || m->request != IDLE) && gAppsUptimeMs - m->activity > 10000u) { direct_fail(m->state == CONNECT ? "CONNECT TIMEOUT" : m->command == 10 ? "INBOX WRITE TIMEOUT" : "GATT TIMEOUT"); return; }
 if (m->command && !m->command_reply && gAppsUptimeMs - m->command_at > 15000u) {
  if (m->command != 10 || m->request != IDLE) { direct_fail("NODE TIMEOUT"); return; }
  /* A missing companion notification after a successful ATT write does
   * not imply link loss. Never blindly repeat a destructive inbox read. */
  m->command = 0; m->inbox_late = true; m->dirty = true;
 }
 pump();
 if (m->signal && m->txsent == m->txlen && m->credits < 4) {
  uint8_t reply[] = {0,0,10,0, 6,0,5,0, 0x13,m->signal,2,0,1,0}; put16(reply,m->handle);
  m->credits++; le_hci_send_acl_packet(reply,sizeof reply); m->signal = 0;
 }
 if (m->request == IDLE && m->command_reply) { m->command = 0; m->command_reply = false; }
 if (m->state == CONFIRM && m->start) {
  m->start = false;
  /* The current companion protocol caps frames at 176 bytes. Require one
   * whole frame per notification before issuing the destructive inbox read. */
  if (m->mtu < 179) { direct_fail("MTU TOO SMALL"); return; }
  m->state = READY; m->next_command = 10; m->dirty = true;
 }
 if (m->state == READY && m->pending && m->start && !m->command && !m->next_command) {
  m->start = false; m->next_command = m->thread >= DIRECT ? 2 : 3;
 }
 if (m->state == READY && !m->pending && !m->command && !m->next_command && m->wake) m->next_command = 10;
 if (!m->notify_len && m->request == IDLE && !m->command && m->next_command) {
  m->command = m->next_command; m->next_command = 0;
  if (m->command == 10) { m->wake = false; m->inbox_due++; }
  request(COMMAND);
 }
}
