/* MESHTASTIC: a foreground Meshtastic terminal for Open UV-5R Mini.
 * Built on the Bluetooth app interface used by UV-5R-Mini-Apps:
 * https://github.com/MegaTheLEGEND/UV-5R-Mini-Apps */
#define APP_BT 1
#include "meshtastic.h"

Mesh *m;

static void enter(void)
{
	uint32_t len;
	m = (Mesh *)SCRATCH_Get(&len);
	if (!m || len < sizeof *m) {
		m = 0;
		return;
	}
	memset(m, 0, sizeof *m);
	scan();
}

static void leave(void)
{
	TEXT_End();
	stop_link();
	if (m)
		memset(m, 0, sizeof *m);
	m = 0;
}

static AppsResult_t key(KEY_Code_t k)
{
	if (!m)
		return APPS_EXIT;
	m->dirty = true;
	if (m->state == READY && m->view == WRITE) {
		TextResult_t result = TEXT_Key(&m->entry, k, gAppsUptimeMs);
		if (result != TEXT_EDITING) {
			m->view = CHAT;
			if (result == TEXT_DONE && m->entry.len) {
				if (m->entry.len + 21u > m->mtu)
					m->note = "SHORTEN FOR BLE";
				else {
					m->pending = true;
					m->scroll = m->page = 0;
					m->note = "WRITING TO NODE";
				}
			} else
				m->edit[0] = 0;
		}
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT) {
		if (m->state != READY || m->view == CHAT)
			return APPS_EXIT;
		if (m->view != CHATS)
			m->scroll = m->page = 0;
		m->view = CHAT;
		return APPS_STAY;
	}
	if (m->state == SCAN) {
		if (k == KEY_ACT_UP && m->selected)
			m->selected--;
		if (k == KEY_ACT_DOWN && m->selected + 1 < m->nodes)
			m->selected++;
		if (k == KEY_ACT_MENU && m->nodes)
			connect_node();
		else if (k == KEY_9)
			scan();
	} else if (m->state == FAILED) {
		if (k == KEY_ACT_MENU || k == KEY_9)
			scan();
	} else if (m->state == READY && m->view == CHATS) {
		/* Open the selected conversation at its latest message. EXIT
		 * returns to the previous reading position instead. */
		if (k == KEY_ACT_MENU) {
			m->view = CHAT;
			m->scroll = m->page = 0;
		}
	} else if (m->state == READY && m->view == INFO) {
		if (k == KEY_9 && !m->pending)
			scan();
	} else if (m->state == READY && m->view == LIST) {
		if (k == KEY_ACT_DOWN && m->scroll + 7 < m->peers)
			m->scroll += 7;
		if (k == KEY_ACT_UP && m->scroll)
			m->scroll -= 7;
	} else if (m->state == READY) {
		if (!m->pending)
			m->note = 0;
		if (k == KEY_0) {
			m->view = CHATS;
			return APPS_STAY;
		}
		if ((k == KEY_1 || k == KEY_ACT_MENU) && !m->pending) {
			m->view = WRITE;
			TEXT_Start(&m->entry, m->edit, TYPED, TEXT_FREE);
		} else if (k == KEY_2 || k == KEY_3) {
			m->view = k == KEY_2 ? LIST : INFO;
			m->scroll = m->page = 0;
		} else if (k == KEY_ACT_UP && m->scroll + 1 < m->messages) {
			m->scroll++;
			m->page = 0;
		} else if (k == KEY_ACT_DOWN && m->scroll) {
			m->scroll--;
			m->page = 0;
		} else if (k == KEY_4)
			m->page ^= 1;
	}
	return APPS_STAY;
}

static void lines(const char *text, unsigned len, bool cursor, unsigned first, unsigned count)
{
	char b[22];
	for (unsigned row = 0; row < count; row++) {
		unsigned i = 0;
		while (i < 21 && (len || cursor)) {
			if (len) {
				b[i++] = *text++;
				len--;
			} else {
				b[i++] = '_';
				cursor = false;
			}
		}
		b[i] = 0;
		Print(first + row, b, COLOR_TEXT);
	}
}

/* Wrap on spaces where possible, keeping enough columns for all 237 bytes
 * across two pages. The break itself consumes the space. */
static unsigned message_lines(const char *text, unsigned len, unsigned rows, int first, unsigned count)
{
	unsigned pos = 0;
	for (unsigned i = 0; i < count && pos < len; i++) {
		unsigned left = len - pos, take = left > 21 ? 21 : left;
		if (left > 21)
			for (unsigned j = take; j > 0 && left - j - 1 <= (rows - i - 1) * 21; j--)
				if (text[pos+j] == ' ') {
					take = j;
					break;
				}
		if (first >= 0)
			lines(text + pos, take, false, i + first, 1);
		pos += take;
		if (text[pos] == ' ')
			pos++;
	}
	return pos;
}

static const char *channel_name(void)
{
	return m->primary[0] ? m->primary : "PRIMARY";
}

/* One conversation today. Keep the picker separate from message history so
 * further channels and peer conversations can share one navigation key. */
static void draw_chats(void)
{
	char b[32], fallback[10];
	Clear("CHATS", "");
	Put(Put(b, "> CH 0  "), channel_name());
	Print(0, b, COLOR_RX);
	Print(1, "  CHANNEL BROADCAST", COLOR_DIM);
	if (m->messages) {
		const Message *last = &m->msg[(m->next + MESSAGES - 1) % MESSAGES];
		Put(Put(b, "LATEST  "), last->own ? "ME" : peer_name(last->from, fallback));
		Print(5, b, COLOR_INFO);
		unsigned n = 0;
		while (last->text[n])
			n++;
		message_lines(last->text, n, 12, 6, 2);
	} else
		Print(5, "No messages yet", COLOR_DIM);
	Print(9, "MENU OPEN   EXIT BACK", COLOR_INFO);
}

static void draw_chat(void)
{
	char b[32], who[10];
	Clear("MESHTASTIC", "CH 0");
	if (!m->messages) {
		Print(0, "CONNECTED", COLOR_RX);
		Print(2, "No broadcasts yet", COLOR_DIM);
		Put(Put(b, "CH 0  "), channel_name());
		Print(4, b, COLOR_INFO);
		Print(5, "CHANNEL BROADCAST", COLOR_TEXT);
	} else {
		const Message *msg = &m->msg[(m->next + MESSAGES - 1 - m->scroll) % MESSAGES];
		char *p = Put(b, msg->own ? "ME > NODE" : peer_name(msg->from, who));
		p = PutInt(Put(p, "  "), m->messages - m->scroll);
		PutInt(Put(p, "/"), m->messages);
		Print(0, b, msg->own ? COLOR_WARN : COLOR_INFO);
		unsigned n = 0;
		while (msg->text[n])
			n++;
		unsigned cut = message_lines(msg->text, n, 12, -1, 6);
		unsigned at = cut < n && m->page ? cut : 0;
		message_lines(msg->text + at, n - at, at ? 6 : 12, 1, 6);
		Print(7, cut < n ? (at ? "4 FIRST HALF" : "4 MORE...") : "UP/DN HISTORY", COLOR_DIM);
	}
	Print(8, m->note ? m->note : "2 PEERS     3 NODE", m->note ? COLOR_WARN : COLOR_DIM);
	Print(9, "0 CHATS     1 WRITE", COLOR_RX);
}

static void digits(char *p, unsigned n)
{
	p[0] = '0' + n / 10;
	p[1] = '0' + n % 10;
}

/* DD/MM HH:MM, UTC. The Mini has no wall clock to calculate ages from. */
static void format_heard(char *p, uint32_t stamp)
{
	static const uint8_t month_days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
	if (!stamp) {
		Put(p, "--/-- --:--");
		return;
	}
	unsigned day = stamp / 86400u, year = 1970, month = 0;
	for (;;) {
		unsigned leap = year % 4 == 0 && year != 2100; /* uint32 seconds end in 2106 */
		if (day < 365 + leap) {
			for (;;) {
				unsigned days = month_days[month] + (month == 1 ? leap : 0);
				if (day < days)
					break;
				day -= days;
				month++;
			}
			break;
		}
		day -= 365 + leap;
		year++;
	}
	Put(p, "00/00 00:00");
	digits(p, day + 1);
	digits(p + 3, month + 1);
	digits(p + 6, stamp / 3600 % 24);
	digits(p + 9, stamp / 60 % 60);
}

static void draw_peers(void)
{
	char b[32], fallback[10];
	Clear("PEERS", "UTC");
	Print(0, "NAME       LAST HEARD", COLOR_DIM);
	if (!m->peers)
		Print(2, "No peers yet", COLOR_DIM);
	for (unsigned i = m->scroll; i < m->peers && i < m->scroll + 7u; i++) {
		const Peer *peer = &m->peer[i];
		char *p = Put(b, peer_name(peer->id, fallback));
		while (p < b + 10)
			*p++ = ' ';
		format_heard(p, peer->heard);
		Print(1 + i - m->scroll, b, COLOR_TEXT);
	}
	PutInt(Put(b, "PEERS "), m->peers);
	Print(8, b, COLOR_INFO);
	Print(9, "UP/DN PAGE  EXIT BACK", COLOR_DIM);
}

static void draw(void)
{
	char b[32];
	if (m->state == FAILED) {
		Clear("MESHTASTIC", "OFF");
		Print(2, m->note, COLOR_WARN);
		if (m->request) {
			static const char *const stage[] = { "", "MTU", "SERVICE", "CHARACTERISTICS", "DESCRIPTORS",
				"NOTIFICATIONS", "CONFIG", "READ", "LONG READ", "SEND" };
			Print(3, stage[m->request], COLOR_DIM);
		}
		Print(5, "Check node is NO_PIN", COLOR_TEXT);
		Print(6, "Disconnect phone", COLOR_TEXT);
		Print(9, "MENU SCAN  EXIT CLOSE", COLOR_INFO);
	} else if (m->state == SCAN) {
		Clear("MESHTASTIC", "SCAN");
		Print(0, "NO_PIN TEST NODES", COLOR_WARN);
		if (!m->nodes)
			Print(3, "Looking for nodes...", COLOR_DIM);
		for (unsigned i = 0; i < m->nodes; i++) {
			const Node *d = &m->node[i];
			char *p = Put(Put(b, i == m->selected ? ">" : " "), d->name);
			UI_FormatHex(Put(p, " "), d->addr[2] << 8 | d->addr[1], 4);
			Print(1 + i, b, i == m->selected ? COLOR_RX : COLOR_TEXT);
		}
		if (m->nodes) {
			Put(PutInt(b, m->node[m->selected].rssi), " dBm");
			Print(7, b, COLOR_DIM);
		}
		Print(8, "UP/DN PICK  9 RESCAN", COLOR_DIM);
		Print(9, "MENU CONNECT", COLOR_INFO);
	} else if (m->state != READY) {
		Clear("MESHTASTIC", "LINK");
		Print(1, m->node[m->selected].name, COLOR_INFO);
		Print(3, m->state == CONNECT ? "Connecting..." : m->state == DISCOVER ? "Finding service..." : "Reading node data...", COLOR_TEXT);
		PutInt(Put(b, "PEERS "), m->peers);
		Print(5, b, COLOR_DIM);
		Print(9, "EXIT CANCEL", COLOR_WARN);
	} else if (m->view == CHATS)
		draw_chats();
	else if (m->view == WRITE) {
		Clear("SEND", TEXT_ModeName(&m->entry));
		Print(0, "BROADCAST CHANNEL 0", COLOR_WARN);
		Print(1, channel_name(), COLOR_INFO);
		lines(m->edit, m->entry.len, true, 3, 3);
		unsigned limit = m->mtu < 21 + TYPED ? m->mtu - 21 : TYPED;
		PutInt(Put(PutInt(b, m->entry.len), "/"), limit);
		Print(6, b, m->entry.len > limit ? COLOR_WARN : COLOR_DIM);
		Print(8, "* DELETE  # ABC/123", COLOR_DIM);
		Print(9, "MENU SEND EXIT CANCEL", COLOR_RX);
	} else if (m->view == INFO) {
		Clear("NODE", "BLE");
		Print(0, m->node[m->selected].name, COLOR_INFO);
		UI_FormatHex(Put(b, "ID !"), m->mine, 8);
		Print(2, m->mine ? b : "ID UNKNOWN", COLOR_TEXT);
		PutInt(Put(b, "MTU "), m->mtu);
		Print(3, b, COLOR_TEXT);
		Print(5, "CHANNEL 0 BROADCAST", COLOR_DIM);
		Print(8, "9 DISCONNECT & SCAN", COLOR_WARN);
		Print(9, "EXIT BACK", COLOR_INFO);
	} else if (m->view == LIST)
		draw_peers();
	else
		draw_chat();
}

static AppsResult_t tick(bool full)
{
	if (!m)
		return APPS_EXIT;
	work();
	bool refresh = gAppsUptimeMs - m->refresh >= 1000u;
	/* Large node databases can arrive at one record per BLE interval. */
	if (full || (m->dirty && (m->state != SYNC || gAppsUptimeMs - m->refresh >= 250u)) ||
	    (refresh && m->state == SCAN)) {
		draw();
		m->refresh = gAppsUptimeMs;
		m->dirty = false;
	}
	return APPS_STAY;
}

USER_APP("MESHTASTIC", enter, key, tick, leave, "NO_PIN TEST NODE\nMENU CONNECT\n0 CHATS\n1 WRITE TO CH 0\n2 PEERS, UTC TIMES\n3 NODE, 9 DISCONNECT\nUP/DN HISTORY\n4 LONG TEXT\nEXIT BACK OR CLOSE\nME > NODE IS BLE ONLY");
