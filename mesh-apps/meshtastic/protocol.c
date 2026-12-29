/* Wire fields from meshtastic/protobufs, meshtastic/mesh.proto. Decode only what the
 * screens use. In particular, only retain the primary channel label, never channel keys. */
#include "meshtastic.h"

typedef struct { const uint8_t *p; unsigned n; } Bytes;
typedef struct { uint32_t v; Bytes b; } Field;

static bool varint(Bytes *s, uint32_t *v)
{
	*v = 0;
	for (unsigned i = 0; i < 10 && s->n; i++) {
		unsigned b = *s->p++;
		s->n--;
		if (i < 5)
			*v |= (uint32_t)(b & 127u) << (7 * i);
		if (!(b & 128))
			return i < 9 || b <= 1;
	}
	return false;
}

/* Check the entire message, including unknown fields, before using a result. */
static Field field(Bytes s, unsigned tag, unsigned wire)
{
	Field found = {0};
	while (s.n) {
		uint32_t k, n = 0, v = 0;
		if (!varint(&s, &k) || !(k >> 3))
			goto invalid;
		switch (k & 7) {
		case 0: if (!varint(&s, &v)) goto invalid; break;
		case 1: n = 8; break;
		case 2: if (!varint(&s, &n)) goto invalid; break;
		case 5: n = 4; break;
		default: goto invalid;
		}
		if (n > s.n)
			goto invalid;
		if (k == (tag << 3 | wire)) {
			if (wire == 5)
				v = s.p[0] | (uint32_t)s.p[1] << 8 | (uint32_t)s.p[2] << 16 | (uint32_t)s.p[3] << 24;
			found = (Field){v, {s.p, n}};
		}
		s.p += n;
		s.n -= n;
	}
	return found;
invalid:
	return (Field){0};
}

static void printable(char *dst, Bytes src, unsigned max)
{
	unsigned i = 0;
	for (; i < src.n && i < max; i++)
		dst[i] = src.p[i] >= 32 && src.p[i] <= 126 ? (char)src.p[i] : '?';
	dst[i] = 0;
}

const char *peer_name(uint32_t id, char fallback[10])
{
	for (unsigned i = 0; i < m->peers; i++)
		if (m->peer[i].id == id && m->peer[i].name[0])
			return m->peer[i].name;
	UI_FormatHex(Put(fallback, "!"), id, 8);
	return fallback;
}

/* Keep the most recently heard peers, including NodeInfo records from before
 * connection. A packet with no timestamp must not invent a new UTC time. */
static void update_peer(uint32_t id, uint32_t utc, Bytes user)
{
	if (!id || id == m->mine || id >= 0xfffffffeu)
		return;
	Peer p = { .id = id };
	unsigned i = 0;
	while (i < m->peers && m->peer[i].id != id)
		i++;
	if (i < m->peers)
		p = m->peer[i];
	else if (i < PEERS)
		m->peers++;
	else {
		if (utc < m->peer[PEERS - 1].heard)
			return;
		i--;
	}
	if (utc > p.heard)
		p.heard = utc;
	Bytes name = field(user, 3, 2).b;
	if (!name.n)
		name = field(user, 2, 2).b;
	if (name.n)
		printable(p.name, name, sizeof p.name - 1);
	while (i && m->peer[i - 1].heard < p.heard) {
		m->peer[i] = m->peer[i - 1];
		i--;
	}
	m->peer[i] = p;
	m->dirty = true;
}

unsigned history(uint32_t thread, unsigned at, Message **out)
{
	unsigned count = 0;
	if (out)
		*out = 0;
	for (unsigned i = 0; i < m->messages; i++) {
		Message *msg = &m->msg[(m->next + MESSAGES - 1 - i) % MESSAGES];
		if (msg->thread == thread && count++ == at && out)
			*out = msg;
	}
	return count;
}

static void add_message(uint32_t thread, uint32_t from, uint32_t id, bool own, Bytes text)
{
	Message *msg = &m->msg[m->next];
	msg->from = from;
	msg->id = id;
	msg->own = own;
	msg->thread = thread;
	msg->unread = !own && (thread != m->thread || m->view != CHAT || m->scroll);
	printable(msg->text, text, BODY);
	m->next = (m->next + 1) % MESSAGES;
	if (m->messages < MESSAGES)
		m->messages++;
	if (m->scroll && thread == m->thread)
		m->scroll++;
	unsigned count = history(m->thread, 0, 0);
	if (m->scroll >= count)
		m->scroll = count ? count - 1 : 0;
	m->dirty = true;
}

void record_sent(void)
{
	add_message(m->thread, m->mine, 0, true, (Bytes){ (const uint8_t *)m->edit, m->entry.len });
	m->edit[0] = 0;
}

static void packet(Bytes pkt)
{
	uint32_t from = field(pkt, 1, 5).v, id = field(pkt, 6, 5).v;
	Bytes data = field(pkt, 4, 2).b, payload = field(data, 2, 2).b;
	unsigned port = field(data, 1, 0).v;
	if (!from || from >= 0xfffffffeu || from == m->mine)
		return;
	update_peer(from, field(pkt, 7, 5).v, port == 4 ? payload : (Bytes){0});
	uint32_t to = field(pkt, 2, 5).v;
	bool direct = m->mine && to == m->mine;
	if (port != 1 || !payload.n || (!direct && (to != 0xffffffffu || field(pkt, 3, 0).v)))
		return;
	uint32_t thread = direct ? from : 0;
	for (unsigned i = 0; i < m->messages; i++)
		if (id && m->msg[i].from == from && m->msg[i].id == id)
			return;
	if (m->view == CHAT && !m->scroll && thread == m->thread) {
		m->page = 0;
		if (!m->pending)
			m->note = 0;
	}
	add_message(thread, from, id, false, payload);
}

void read_radio(const uint8_t *buf, unsigned n)
{
	Bytes s = { buf, n };
	Bytes info = field(s, 3, 2).b, node = field(s, 4, 2).b, pkt = field(s, 2, 2).b;
	/* FromRadio.channel -> Channel.settings -> ChannelSettings.name.
	 * An omitted index is zero. A secondary channel must never relabel it. */
	Bytes channel = field(s, 10, 2).b;
	if (channel.n && !field(channel, 1, 0).v && field(channel, 3, 0).v == 1) {
		Bytes name = field(field(channel, 2, 2).b, 3, 2).b;
		printable(m->primary, name, sizeof m->primary - 1);
		m->dirty = true;
	}
	if (info.n)
		m->mine = field(info, 1, 0).v;
	if (node.n)
		update_peer(field(node, 1, 0).v, field(node, 5, 5).v, field(node, 2, 2).b);
	if (pkt.n)
		packet(pkt);
	if (field(s, 7, 0).v == m->nonce && m->nonce && m->state == SYNC) {
		m->state = READY;
		m->dirty = true;
	}
	if (field(s, 8, 0).v && m->state == READY)
		fail("NODE RESTARTED");
}

/* ToRadio.packet -> MeshPacket(to=peer or broadcast, decoded=Data(TEXT_MESSAGE_APP, text)).
 * Channel zero is the protobuf default. Use a new ID even for repeated text. */
unsigned write_text(uint8_t *out)
{
	unsigned n = m->entry.len;
	uint32_t to = m->thread ? m->thread : 0xffffffffu;
	uint8_t prefix[] = { 0x0a, (uint8_t)(16 + n + (m->thread ? 2 : 0)), 0x15,
	                     (uint8_t)to, (uint8_t)(to >> 8), (uint8_t)(to >> 16), (uint8_t)(to >> 24),
	                     0x22, (uint8_t)(4 + n), 0x08, 1, 0x12, (uint8_t)n };
	memcpy(out, prefix, sizeof prefix);
	memcpy(out + sizeof prefix, m->edit, n);
	if (!++m->packet_id)
		m->packet_id++;
	unsigned at = sizeof prefix + n;
	out[at++] = 0x35; /* MeshPacket.id, fixed32 */
	for (unsigned i = 0; i < 4; i++)
		out[at++] = (uint8_t)(m->packet_id >> (8*i));
	if (m->thread) {
		out[at++] = 0x50; /* MeshPacket.want_ack */
		out[at++] = 1;
	}
	return at;
}
