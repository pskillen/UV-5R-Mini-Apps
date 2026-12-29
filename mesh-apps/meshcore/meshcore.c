/* MeshCore via a computer paired to both devices. See bridge.py.
 * Shared keypad and LCD conventions with the Meshtastic app in this fork. */
#define APP_BT 1
#include "meshcore.h"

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
	BTPAIR_Enter();
	BT_Init(receive);
}

static void leave(void)
{
	TEXT_End();
	BTPAIR_Leave();
	BT_Init(0);
	if (m)
		memset(m, 0, sizeof *m);
	m = 0;
}

static char *label(char *b, unsigned id)
{
	if (id < DIRECT)
		return PutInt(Put(b, "CHANNEL "), id);
	return Put(Put(b, "DM "), m->peer[id - DIRECT].name);
}

static void open_chat(uint32_t id)
{
	if (m->thread != id)
		m->edit[0] = 0; /* never move a draft to another recipient */
	m->thread = id;
	m->view = CHAT;
	m->note = 0;
	m->scroll = m->page = 0;
}

static void pick(View view)
{
	m->view = view;
	m->cursor = 0;
	if (view == LIST) {
		m->choices = m->peers;
		for (unsigned i = 0; i < m->peers; i++)
			m->targets[i] = DIRECT + i;
		return;
	}
	m->choices = 1;
	m->targets[0] = 0;
	for (unsigned i = 0; i < m->messages; i++) {
		uint32_t id = m->msg[(m->next + MESSAGES - 1 - i) % MESSAGES].thread;
		unsigned j = 0;
		while (j < m->choices && m->targets[j] != id)
			j++;
		if (j == m->choices)
			m->targets[m->choices++] = id;
		if (id == m->thread)
			m->cursor = j;
	}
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
				m->start = m->pending = true;
				m->scroll = m->page = 0;
				m->note = "SENDING...";
			} else
				m->edit[0] = 0;
		}
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT) {
		if (m->state != READY || m->view == CHAT)
			return APPS_EXIT;
		m->view = CHAT;
		return APPS_STAY;
	}
	if (m->state == CONFIRM && k == KEY_ACT_MENU)
		m->start = true;
	else if (m->state == READY && m->pending) {
		return APPS_STAY;
	} else if (m->state == READY && (m->view == CHATS || m->view == LIST)) {
		if (k == KEY_ACT_UP && m->cursor)
			m->cursor--;
		if (k == KEY_ACT_DOWN && m->cursor + 1 < m->choices)
			m->cursor++;
		if (k == KEY_ACT_MENU && m->cursor < m->choices)
			open_chat(m->targets[m->cursor]);
	} else if (m->state == READY && m->view == INFO) {
		return APPS_STAY;
	} else if (m->state == READY) {
		m->note = 0;
		if (k == KEY_0) {
			pick(CHATS);
			return APPS_STAY;
		}
		if (k == KEY_1 || k == KEY_ACT_MENU) {
			if (m->thread >= DIRECT && !m->peer[m->thread - DIRECT].writable) {
				m->note = "CONTACT NOT LISTED";
				return APPS_STAY;
			}
			m->view = WRITE;
			TEXT_Start(&m->entry, m->edit, TYPED, TEXT_FREE);
		} else if (k == KEY_2 || k == KEY_3) {
			if (k == KEY_2)
				pick(LIST);
			else
				m->view = INFO;
		} else if (k == KEY_ACT_UP && m->scroll + 1u < history(m->thread, 0, 0)) {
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

static unsigned unread(uint32_t id)
{
	unsigned n = 0;
	for (unsigned i = 0; i < m->messages; i++)
		if (m->msg[i].thread == id && m->msg[i].unread)
			n++;
	return n;
}

static void draw_chats(void)
{
	char b[32];
	Clear("CHATS", "");
	unsigned base = m->cursor / 5 * 5;
	for (unsigned i = base; i < m->choices && i < base + 5; i++) {
		uint32_t id = m->targets[i];
		unsigned n = unread(id);
		char *p = Put(b, i == m->cursor ? ">" : " ");
		p = label(p, id);
		if (n)
			PutInt(Put(p, " *"), n);
		Print(i - base, b, i == m->cursor ? COLOR_RX : COLOR_TEXT);
	}
	Message *last;
	history(m->targets[m->cursor], 0, &last);
	if (last) {
		Print(5, last->own ? "LATEST FROM ME" : "LATEST RECEIVED", COLOR_INFO);
		unsigned n = 0;
		while (last->text[n])
			n++;
		message_lines(last->text, n, 12, 6, 2);
	} else
		Print(5, "No messages yet", COLOR_DIM);
	Print(9, "UP/DN PICK  MENU OPEN", COLOR_INFO);
}

static void draw_chat(void)
{
	char b[36];
	Message *msg;
	unsigned total = history(m->thread, m->scroll, &msg);
	Clear("MESHCORE", m->thread >= DIRECT ? "DM" : "GROUP");
	char *p = label(b, m->thread);
	if (!msg) {
		Print(0, b, COLOR_INFO);
		if (m->thread >= DIRECT)
			Print(1, m->peer[m->thread - DIRECT].prefix, COLOR_DIM);
		else
			Print(1, "CHANNEL BROADCAST", COLOR_WARN);
		Print(4, "No messages yet", COLOR_DIM);
	} else {
		msg->unread = false;
		p = PutInt(Put(p, " "), total - m->scroll);
		PutInt(Put(p, "/"), total);
		Print(0, b, msg->own ? COLOR_WARN : COLOR_INFO);
		unsigned n = 0;
		while (msg->text[n])
			n++;
		unsigned cut = message_lines(msg->text, n, 12, -1, 6);
		unsigned at = cut < n && m->page ? cut : 0;
		message_lines(msg->text + at, n - at, at ? 6 : 12, 1, 6);
		Print(7, cut < n ? (at ? "4 FIRST HALF" : "4 MORE...") : "UP/DN HISTORY", COLOR_DIM);
	}
	Print(8, m->note ? m->note : msg && msg->own ? "FROM ME" : "2 PEERS     3 NODE",
	      m->note || (msg && msg->own) ? COLOR_WARN : COLOR_DIM);
	bool waiting = false;
	for (unsigned i = 0; i < m->messages; i++)
		waiting |= m->msg[i].unread;
	Print(9, waiting ? "0 CHATS *   1 WRITE" : "0 CHATS     1 WRITE", waiting ? COLOR_WARN : COLOR_RX);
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
	char b[32];
	Clear("PEERS", "UTC");
	Print(0, "NAME      LAST ADVERT", COLOR_DIM);
	if (!m->choices)
		Print(2, "No peers yet", COLOR_DIM);
	unsigned base = m->cursor / 7 * 7;
	for (unsigned i = base; i < m->choices && i < base + 7; i++) {
		Peer *peer = &m->peer[m->targets[i] - DIRECT];
		b[0] = i == m->cursor ? '>' : ' ';
		char *p = Put(b + 1, peer->name);
		while (p < b + 10)
			*p++ = ' ';
		format_heard(p, peer->heard);
		Print(1 + i - base, b, i == m->cursor ? COLOR_RX : COLOR_TEXT);
	}
	if (m->choices) {
		char *p = Put(b, m->peer[m->targets[m->cursor] - DIRECT].prefix);
		PutInt(Put(PutInt(Put(p, " "), m->cursor + 1), "/"), m->choices);
		Print(8, b, COLOR_INFO);
	}
	Print(9, "UP/DN PICK   MENU DM", COLOR_DIM);
}

static void draw(void)
{
	char b[32];
	if (m->state == FAILED) {
		Clear("MESHCORE", "OFF");
		Print(2, m->note, COLOR_WARN);
		Print(5, "Reopen app and", COLOR_TEXT);
		Print(6, "restart bridge.py", COLOR_TEXT);
		Print(9, "EXIT CLOSE", COLOR_INFO);
	} else if (m->state == WAIT) {
		Clear("MESHCORE", "PC");
		Print(0, "BLUETOOTH BRIDGE", COLOR_RX);
		Print(2, "Pair PC in Open BT", COLOR_TEXT);
		Print(3, "before opening app", COLOR_TEXT);
		Print(5, "Run bridge.py on PC", COLOR_TEXT);
		if (BT_IsConnected())
			Print(7, m->pair, COLOR_WARN);
		Print(9, "EXIT CLOSE", COLOR_INFO);
	} else if (m->state == SYNC || m->state == CONFIRM) {
		Clear("MESHCORE", "PC");
		Print(0, m->node, COLOR_RX);
		Print(1, m->mine, COLOR_DIM);
		PutInt(Put(b, "CONTACTS "), m->peers);
		Print(3, b, COLOR_TEXT);
		if (m->state == SYNC)
			Print(5, "Loading contacts...", COLOR_DIM);
		else {
			Print(5, "Reading clears node", COLOR_WARN);
			Print(6, "inbox. Last 24 kept", COLOR_WARN);
			Print(7, "until app closes.", COLOR_WARN);
			Print(9, "MENU READ  EXIT STOP", COLOR_INFO);
		}
	} else if (m->view == CHATS)
		draw_chats();
	else if (m->view == WRITE) {
		Clear("SEND", TEXT_ModeName(&m->entry));
		label(b, m->thread);
		Print(0, b, COLOR_RX);
		if (m->thread >= DIRECT)
			Print(1, m->peer[m->thread - DIRECT].prefix, COLOR_INFO);
		else
			Print(1, "CHANNEL BROADCAST", COLOR_WARN);
		lines(m->edit, m->entry.len, true, 3, 3);
		PutInt(Put(PutInt(b, m->entry.len), "/"), TYPED);
		Print(6, b, COLOR_DIM);
		Print(8, "* DELETE  # ABC/123", COLOR_DIM);
		Print(9, "MENU SEND EXIT CANCEL", COLOR_RX);
	} else if (m->view == INFO) {
		Clear("NODE", "PC");
		Print(0, m->node, COLOR_RX);
		Print(1, m->mine, COLOR_INFO);
		Print(3, "VIA BLUETOOTH BRIDGE", COLOR_TEXT);
		PutInt(Put(b, "PEERS "), m->peers);
		Print(5, b, COLOR_INFO);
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
	if (full || (m->dirty && (m->state != SYNC || gAppsUptimeMs - m->refresh >= 250u))) {
		draw();
		m->refresh = gAppsUptimeMs;
		m->dirty = false;
	}
	return APPS_STAY;
}

USER_APP("MESHCORE", enter, key, tick, leave, "PC BRIDGE REQUIRED\nPAIR PC IN OPEN BT\nMENU READ INBOX\n0 CHATS\n1 WRITE IN CHAT\n2 PEERS, MENU FOR DM\n3 NODE\nUP/DN HISTORY\n4 LONG TEXT\nEXIT BACK OR CLOSE");
