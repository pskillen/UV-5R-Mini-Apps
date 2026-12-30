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

static unsigned text_limit(void)
{
	unsigned overhead = m->thread ? 23 : 21;
	return m->mtu < overhead + TYPED ? m->mtu - overhead : TYPED;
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
			m->targets[i] = m->peer[i].id;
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
	if (m->state != PAIR)
		m->dirty = true;
	if (m->state == READY && m->view == WRITE) {
		TextResult_t result = TEXT_Key(&m->entry, k, gAppsUptimeMs);
		if (result != TEXT_EDITING) {
			m->view = CHAT;
			if (result == TEXT_DONE && m->entry.len) {
				if (m->entry.len > text_limit())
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
	if (m->state == PAIR) {
		if (k == KEY_ACT_EXIT) {
			fail("PAIR CANCELLED");
			return APPS_STAY;
		}
		const BleCentralFeature_t *pair_api = BLE_Central();
		if (!pair_api || pair_api->status(m->handle) != BLE_CENTRAL_PIN)
			return APPS_STAY;
		int digit = KEY_Digit(k);
		if (digit >= 0 && m->pin_len < 6) {
			m->pin[m->pin_len++] = (char)('0' + digit);
			m->mask_dirty = true;
		} else if (k == KEY_STAR && m->pin_len) {
			m->pin[--m->pin_len] = 0;
			m->mask_dirty = true;
		} else if (k == KEY_ACT_MENU && m->pin_len == 6) {
			uint32_t pin = 0;
			for (unsigned i = 0; i < 6; i++)
				pin = pin * 10 + (unsigned)(m->pin[i] - '0');
			memset(m->pin, 0, sizeof m->pin);
			m->pin_len = 0;
			const BleCentralFeature_t *api = BLE_Central();
			if (!api || !api->pair(m->handle, pin))
				fail("PAIR FAILED");
		}
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT) {
		if (m->state == MODE) {
			m->state = SCAN;
			return APPS_STAY;
		}
		if (m->state != READY || m->view == CHAT)
			return APPS_EXIT;
		m->view = CHAT;
		return APPS_STAY;
	}
	if (m->state == SCAN) {
		if (k == KEY_ACT_UP && m->selected)
			m->selected--;
		if (k == KEY_ACT_DOWN && m->selected + 1 < m->nodes)
			m->selected++;
		if (k == KEY_ACT_MENU && m->nodes)
			m->state = MODE;
		else if (k == KEY_9)
			scan();
	} else if (m->state == MODE) {
		if (k == KEY_ACT_UP || k == KEY_ACT_DOWN)
			m->pin_mode = !m->pin_mode;
		if (k == KEY_ACT_MENU) {
			if (m->pin_mode && !BLE_Central())
				fail("UPDATE SYSTEM FOR PIN");
			else
				connect_node();
		}
	} else if (m->state == FAILED) {
		if (k == KEY_ACT_MENU || k == KEY_9)
			scan();
	} else if (m->state == READY && m->pending) {
		/* The recipient remains fixed until the write has completed. */
		return APPS_STAY;
	} else if (m->state == READY && (m->view == CHATS || m->view == LIST)) {
		if (k == KEY_ACT_UP && m->cursor)
			m->cursor--;
		if (k == KEY_ACT_DOWN && m->cursor + 1 < m->choices)
			m->cursor++;
		if (k == KEY_ACT_MENU && m->cursor < m->choices)
			open_chat(m->targets[m->cursor]);
	} else if (m->state == READY && m->view == INFO) {
		if (k == KEY_9)
			scan();
	} else if (m->state == READY) {
		m->note = 0;
		if (k == KEY_0) {
			pick(CHATS);
			return APPS_STAY;
		}
		if (k == KEY_1 || k == KEY_ACT_MENU) {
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

static const char *channel_name(void)
{
	return m->primary[0] ? m->primary : "PRIMARY";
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
	char b[32], fallback[10];
	Clear("CHATS", "");
	unsigned base = m->cursor / 5 * 5;
	for (unsigned i = base; i < m->choices && i < base + 5; i++) {
		uint32_t id = m->targets[i];
		unsigned n = unread(id);
		char *p = Put(b, i == m->cursor ? ">" : " ");
		p = Put(p, id ? "DM " : "#0 ");
		p = Put(p, id ? peer_name(id, fallback) : channel_name());
		if (n)
			PutInt(Put(p, " *"), n);
		Print(i - base, b, i == m->cursor ? COLOR_RX : COLOR_TEXT);
	}
	Message *last;
	history(m->targets[m->cursor], 0, &last);
	if (last) {
		Put(Put(b, "LATEST  "), last->own ? "ME" : peer_name(last->from, fallback));
		Print(5, b, COLOR_INFO);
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
	char b[32], who[10];
	Message *msg;
	unsigned total = history(m->thread, m->scroll, &msg);
	Clear("MESHTASTIC", m->thread ? "DM" : "CH 0");
	if (!msg && m->thread) {
		Put(Put(b, "DM TO "), peer_name(m->thread, who));
		Print(0, b, COLOR_INFO);
		UI_FormatHex(Put(b, "!"), m->thread, 8);
		Print(1, b, COLOR_DIM);
		Print(4, "1 WRITE TO THIS PEER", COLOR_TEXT);
	} else if (!msg) {
		Print(0, "CONNECTED", COLOR_RX);
		Print(2, "No broadcasts yet", COLOR_DIM);
		Put(Put(b, "CH 0  "), channel_name());
		Print(4, b, COLOR_INFO);
		Print(5, "CHANNEL BROADCAST", COLOR_TEXT);
	} else {
		msg->unread = false;
		char *p = Put(b, msg->own ? (m->thread ? "TO " : "ME > NODE") : "");
		if (!msg->own || m->thread)
			p = Put(p, peer_name(m->thread ? m->thread : msg->from, who));
		p = PutInt(Put(p, "  "), total - m->scroll);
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
	Print(8, m->note ? m->note : "2 PEERS     3 NODE", m->note ? COLOR_WARN : COLOR_DIM);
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
	char b[32], fallback[10];
	Clear("PEERS", "UTC");
	Print(0, "NAME       LAST HEARD", COLOR_DIM);
	if (!m->choices)
		Print(2, "No peers yet", COLOR_DIM);
	unsigned base = m->cursor / 7 * 7;
	for (unsigned i = base; i < m->choices && i < base + 7; i++) {
		uint32_t id = m->targets[i], stamp = 0;
		for (unsigned j = 0; j < m->peers; j++)
			if (m->peer[j].id == id)
				stamp = m->peer[j].heard;
		b[0] = i == m->cursor ? '>' : ' ';
		char *p = Put(b + 1, peer_name(id, fallback));
		while (p < b + 10)
			*p++ = ' ';
		format_heard(p, stamp);
		Print(1 + i - base, b, i == m->cursor ? COLOR_RX : COLOR_TEXT);
	}
	if (m->choices) {
		UI_FormatHex(Put(b, "!"), m->targets[m->cursor], 8);
		PutInt(Put(PutInt(Put(b + 9, "  "), m->cursor + 1), "/"), m->choices);
		Print(8, b, COLOR_INFO);
	}
	Print(9, "UP/DN PICK   MENU DM", COLOR_DIM);
}

static void draw_pin(void)
{
	char masked[7];
	for (unsigned i = 0; i < 6; i++)
		masked[i] = i < m->pin_len ? '*' : '_';
	masked[6] = 0;
	Print(3, masked, COLOR_TEXT);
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
		Print(5, "Check node and mode", COLOR_TEXT);
		Print(6, "Disconnect phone", COLOR_TEXT);
		Print(9, "MENU SCAN  EXIT CLOSE", COLOR_INFO);
	} else if (m->state == SCAN) {
		Clear("MESHTASTIC", "SCAN");
		Print(0, "SELECT A NODE", COLOR_INFO);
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
	} else if (m->state == MODE) {
		Clear("BLUETOOTH", "MODE");
		Print(1, m->node[m->selected].name, COLOR_INFO);
		Print(3, m->pin_mode ? "  NO_PIN" : "> NO_PIN", m->pin_mode ? COLOR_DIM : COLOR_RX);
		Print(4, m->pin_mode ? "> PIN" : "  PIN", m->pin_mode ? COLOR_RX : COLOR_DIM);
		Print(7, "Match node setting", COLOR_TEXT);
		Print(9, "UP/DN  MENU  EXIT", COLOR_INFO);
	} else if (m->state == PAIR) {
		Clear("BLUETOOTH", "PAIR");
		if (m->pin_prompt) {
			Print(1, "Enter node PIN", COLOR_INFO);
			draw_pin();
			Print(7, "* DELETE", COLOR_DIM);
			Print(9, "MENU OK  EXIT CANCEL", COLOR_INFO);
		} else {
			Print(3, "Pairing...", COLOR_TEXT);
			Print(9, "EXIT CANCEL", COLOR_WARN);
		}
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
		if (m->thread) {
			char fallback[10];
			Put(Put(b, "DM TO "), peer_name(m->thread, fallback));
			Print(0, b, COLOR_RX);
			UI_FormatHex(Put(b, "!"), m->thread, 8);
			Print(1, b, COLOR_INFO);
		} else {
			Print(0, "BROADCAST CHANNEL 0", COLOR_WARN);
			Print(1, channel_name(), COLOR_INFO);
		}
		lines(m->edit, m->entry.len, true, 3, 3);
		unsigned limit = text_limit();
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
		Print(5, "CH 0 + DIRECT TEXT", COLOR_DIM);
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
	} else if (m->state == PAIR && m->pin_prompt && m->mask_dirty)
		draw_pin();
	m->mask_dirty = false;
	return APPS_STAY;
}

USER_APP("MESHTASTIC", enter, key, tick, leave, "SELECT NODE AND MODE\nMENU CONNECT\n0 CHATS\n1 WRITE IN CHAT\n2 PEERS, MENU FOR DM\n3 NODE, 9 DISCONNECT\nUP/DN HISTORY\n4 LONG TEXT\nEXIT BACK OR CLOSE\nME > NODE IS BLE ONLY");
