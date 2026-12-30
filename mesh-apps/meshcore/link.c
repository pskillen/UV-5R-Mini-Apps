#include "meshcore.h"

void receive(const uint8_t *data, uint16_t n)
{
	if (!m)
		return;
	while (n--) {
		uint8_t c = *data++;
		if (m->complete || m->used == sizeof m->rx - 1 || (c != '\n' && (c < 32 || c > 126))) {
			m->overflow = true;
			return;
		}
		if (c == '\n') {
			m->rx[m->used] = 0;
			m->complete = true;
		} else
			m->rx[m->used++] = c;
	}
}

unsigned history(unsigned thread, unsigned at, Message **out)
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

static void add(unsigned thread, const char *text, bool own)
{
	Message *msg = &m->msg[m->next];
	if (!own && m->thread == thread && !m->pending)
		m->note = 0;
	if (m->scroll && m->thread == thread)
		m->scroll++;
	msg->thread = thread;
	if (thread >= DIRECT)
		memcpy(msg->prefix, m->peer[thread - DIRECT].prefix, 13);
	msg->own = own;
	msg->unread = !own;
	Put(msg->text, text);
	m->next = (m->next + 1) % MESSAGES;
	if (m->messages < MESSAGES)
		m->messages++;
	unsigned n = history(m->thread, 0, 0);
	if (m->scroll >= n)
		m->scroll = n ? n - 1 : 0;
}

static bool hex(const char *s, unsigned n, unsigned *out)
{
	unsigned v = 0;
	while (n--) {
		char c = *s++;
		if (c >= '0' && c <= '9')
			v = v * 16 + c - '0';
		else if (c >= 'A' && c <= 'F')
			v = v * 16 + c - 'A' + 10;
		else
			return false;
	}
	*out = v;
	return true;
}

static unsigned contact(const char *s)
{
	for (unsigned i = 0; i < m->peers; i++) {
		unsigned j = 0;
		while (j < 12 && m->peer[i].prefix[j] == s[j])
			j++;
		if (j == 12)
			return i;
	}
	return m->peers;
}

static unsigned sender(const char *s)
{
	unsigned i = contact(s);
	if (i == m->peers && i < PEERS + MESSAGES) {
		Peer *p = &m->peer[m->peers++];
		memcpy(p->prefix, s, 12);
		memcpy(p->name, s, 9); /* read only until listed by the node */
	}
	return i;
}

/* bridge.py sends only printable ASCII. IDs are six bytes in wire order. */
static bool parse(void)
{
	char *s = m->rx + 1;
	unsigned n = m->used, id;
	char kind = m->rx[0];
	if (kind == '?' && n == 1 && m->state == WAIT)
		return true;
	if (kind == 'N' && m->state == WAIT && n >= 14 && n <= 34 && hex(s, 12, &id)) {
		memcpy(m->mine, s, 12);
		Put(m->node, s + 12);
		m->state = SYNC;
		return true;
	}
	if (kind == 'P' && m->state == SYNC && n >= 22 && n <= 30 && m->peers < PEERS &&
	    hex(s, 12, &id) && hex(s + 12, 8, &id) && contact(s) == m->peers) {
		Peer *p = &m->peer[m->peers++];
		memcpy(p->prefix, s, 12);
		p->heard = id;
		p->writable = true;
		Put(p->name, s + 20);
		return true;
	}
	if (n == 1 && kind == 'R' && m->state == SYNC) {
		/* Contacts may be in a different order after a retry. At most
		 * MESSAGES extra read-only slots are needed for missing contacts. */
		for (unsigned i = 0; i < m->messages; i++)
			if (m->msg[i].thread >= DIRECT)
				m->msg[i].thread = DIRECT + sender(m->msg[i].prefix);
		m->state = CONFIRM;
		return true;
	}
	if (n == 1 && kind == '.' && m->state >= SYNC)
		return true;
	if (m->state != READY)
		return false;
	if (n == 1 && (kind == 'S' || kind == 'E') && m->pending) {
		m->pending = false;
		if (kind == 'S') {
			add(m->thread, m->edit, true);
			m->edit[0] = 0;
			m->note = "NODE ACCEPTED";
		} else
			m->note = "REJECTED  1 EDIT";
		return true;
	}
	if (kind == 'C' && n > 3 && n <= BODY + 3 && hex(s, 2, &id)) {
		add(id, s + 2, false);
		return true;
	}
	if (kind == 'D' && n > 13 && n <= BODY + 13 && hex(s, 12, &id)) {
		unsigned i = sender(s);
		if (i == PEERS + MESSAGES)
			return false;
		add(DIRECT + i, s + 12, false);
		return true;
	}
	return false;
}

bool direct_line(const char *line)
{
 unsigned n = 0;
 while (line[n] && n < sizeof m->rx - 1) { m->rx[n] = line[n]; n++; }
 if (line[n]) return false;
 m->rx[n] = 0; m->used = n;
 bool ok = parse();
 m->used = 0; m->dirty = true;
 return ok;
}

static void fail(const char *why)
{
	if (m->view == WRITE)
		TEXT_End();
	m->state = FAILED;
	m->note = m->pending ? "SEND UNKNOWN" : why;
	m->dirty = true;
}

static bool send_line(char *b, unsigned n)
{
	b[n++] = '\n';
	if (!BT_Send((const uint8_t *)b, n))
		return true;
	fail("BRIDGE LOST");
	return false;
}

void work(void)
{
	if (m->direct) { direct_work(); return; }
	if (m->state == CHOOSE) return;
	bool big;
	if (m->state == FAILED)
		return;
	if (BTPAIR_Tick(m->pair, &big) && m->state == WAIT)
		m->dirty = true;
	if (m->overflow) {
		fail("BAD BRIDGE FRAME");
		return;
	}
	if (m->complete) {
		if (!parse()) {
			fail("BAD BRIDGE FRAME");
			return;
		}
		m->activity = gAppsUptimeMs;
		m->dirty |= m->rx[0] != '.';
		m->used = 0;
		m->complete = false;
		if (BT_Send((const uint8_t *)"+\n", 2)) {
			fail("BRIDGE LOST");
			return;
		}
	}
	if (m->state == WAIT)
		return;
	if (!BT_IsConnected() || gAppsUptimeMs - m->activity > 25000u ||
	    (m->pending && !m->start && gAppsUptimeMs - m->sent > 20000u)) {
		fail("BRIDGE LOST");
		return;
	}
	if (!m->start)
		return;
	m->start = false;
	if (m->state == CONFIRM) {
		if (BT_Send((const uint8_t *)"G\n", 2))
			fail("BRIDGE LOST");
		else
			m->state = READY;
		return;
	}
	char line[14 + TYPED], *p;
	if (m->thread >= DIRECT)
		p = Put(Put(line, "D"), m->peer[m->thread - DIRECT].prefix);
	else {
		line[0] = 'C';
		UI_FormatHex(line + 1, m->thread, 2);
		p = line + 3;
	}
	p = Put(p, m->edit);
	m->sent = gAppsUptimeMs;
	send_line(line, p - line);
}
