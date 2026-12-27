// BITCHAT: the chat of the Bitchat mesh over Bluetooth LE, by itself: radios with this app and phones with Bitchat find each other,
// everybody reads the public chat, two can have a private one, and the radio passes messages on.
//
// The protocol is the one of permissionlesstech/bitchat (public domain, Unlicense), worked out from its source; the code here is
// ours. The radio is both sides of Bluetooth: it advertises the Bitchat service, and looks for others that do and connects to them;
// up to three links at once. What comes on one goes out on the others (ttl one less), also the kinds it doesn't read itself. Its name and
// messages are signed with Ed25519, with keys made new each time the app opens. Nothing is stored. Others' signatures are checked.
// Private chats are Noise_XX_25519_ChaChaPoly_SHA256, with the marks of what came and was read. The cryptography is the system's
// (driver/crypt.h). No groups, pictures, voice or internet.
//
// bitchat.hpp what the files share, link.cpp Bluetooth, mesh.cpp the packets, private.cpp the private chats, inflate.cpp unpacking; here the
// app itself, its keys and screens.
#include "bitchat.hpp"

enum { V_CHAT, V_WRITE, V_NICK, V_PEERS, V_PRIV, V_KEYS };
Work    *W;
Link    *L, *s_l;
uint8_t  s_peers, s_msgs, s_scroll;
bool     s_dirty;
bool     s_adv, s_scan;
uint8_t  s_try;
uint16_t s_bad;
u32      s_ann, s_next;
u64      s_time;
u32      s_time_at;

static TextEntry_t s_te;
static uint8_t     s_view, s_back, s_sel;
static bool        s_full;
static u32         s_refs;
constexpr u64      WRITTEN = 1795996800000u;  // 2026-11-30: the radio has no clock, and radios alone need no right one
static const char *s_note;
static bool        s_runs, s_ends;            // in the background; not to be

static void bt_off();
static void behind(bool run);

static bool bt_on()
{
	W->ring_r = W->ring_w = 0;
	gBtRaw.adv = ADV;
	gBtRaw.adv_len = sizeof ADV;
	gBtRaw.ver = 1;
	gBtRaw.acl = acl;
	gBtRaw.evt = evt;
	gBtRaw.own = W;
	W->links = L = BT_Raw(true) ? static_cast<Link *>(malloc(LINKS * sizeof *L)) : nullptr;   // of Bluetooth's heap
	if (!L) {
		bt_off();
		return false;
	}
	memset(static_cast<void *>(L), 0, LINKS * sizeof *L);
	s_adv = true;
	s_scan = false;
	s_try = 0;
	s_next = gAppsUptimeMs + (u32)Random(2000);
	return true;
}

static void enter()
{
	u32 len;

	s_full = s_dirty = true;
	s_view = V_CHAT;
	if (s_runs)                                 // it was in the background
		return;
	W = reinterpret_cast<Work *>(SCRATCH_Get(&len));
	memset(static_cast<void *>(W), 0, sizeof *W);
	if (!(BT_Caps() & BT_CAP_LE_DATA)) {
		return;
	}
	random32(W->plain);                         // new keys
	CRYPT_EdKey(&W->c, W->plain, W->secret, W->pub);
	random32(W->sk);
	(void)CRYPT_X25519(&W->c, W->noise, W->sk, 0);
	CRYPT_Sha256(W->plain, W->noise, 32, 0, 0);
	memcpy(W->id, W->plain, 8);
	s_time = WRITTEN;
	s_time_at = gAppsUptimeMs;
	bt_on();
}

static void leave()
{
	TEXT_End();
	s_runs = !s_ends && gBtRaw.acl == acl && APP_Background(behind);
	if (s_runs)
		return;
	bt_off();
	if (W)                                      // the keys too
		memset(static_cast<void *>(W), 0, sizeof *W);
}

static void bt_off()
{
	if (gBtRaw.acl == acl) {
		if (s_scan)
			BT_LeScanStop();
		if (s_try)
			ll_hci_create_conn_cancel();
		for (int i = 0; L && i < LINKS; i++)
			if (L[i].up)
				ll_hci_disconnect(L[i].handle, 0x13);
		for (int i = 0; i < 25; i++) {          // they get to say so
			BT_LeReport_t none;
			SYSTEM_WatchdogClear();
			SYSTEM_DelayMs(10);
			(void)BT_LePoll(&none);
		}
		gBtRaw.acl = 0;
		gBtRaw.evt = 0;
		if (L)
			free(L);
		L = 0;
		BT_Raw(false);
		gBtRaw.adv = 0;
		gBtRaw.ver = 0;
		gBtRaw.links = 0;
	}
}

static void say()
{
	Msg *m;
	unsigned n = 0;

	while (W->edit[n])
		n++;
	if (!n)
		return;
	if (s_back == V_PRIV) {
		static const char HEX[] = "0123456789ABCDEF";
		char who[NICK + 1];
		name_of(who, W->with);
		m = add(who);
		m->color = OWN;
		m->kind = M_WAIT;
		memcpy(m->id, W->with, 8);
		Put(m->text, W->edit);
		for (int i = 0, k = 0; i < REF; i++) {  // a UUID: the message's number, who we are
			if (i == 8 || i == 13 || i == 18 || i == 23)
				m->ref[i] = '-';
			else {
				m->ref[i] = HEX[k < 8 ? s_refs >> (28 - 4 * k) & 15u : k == 12 ? 4 : k == 16 ? 8 : W->id[(k - 8) / 2 % 8] >> (k & 1 ? 0 : 4) & 15];
				k++;
			}
		}
		s_refs++;
		W->edit[0] = 0;
		if (!linked())
			s_note = "WAITS FOR A LINK";
		return;
	}
	s_note = send(T_MESSAGE, (const uint8_t *)W->edit, n) ? 0 : "NOBODY IN REACH";
	if (s_note)
		return;
	m = add(gRadioName);
	m->color = OWN;
	Put(m->text, W->edit);
	W->edit[0] = 0;
}

static AppsResult_t key(KEY_Code_t k)
{
	s_dirty = true;
	if (s_view == V_WRITE || s_view == V_NICK) {
		TextResult_t r = TEXT_Key(&s_te, k, gAppsUptimeMs);
		if (r == TEXT_EDITING)
			return APPS_STAY;
		if (r == TEXT_DONE && s_view == V_WRITE)
			say();
		if (s_view == V_NICK) {
			if (r == TEXT_DONE)                 // the radio's, everywhere
				(void)NAME_Set(W->edit);
			W->edit[0] = 0;
			s_ann = gAppsUptimeMs;
		}
		s_view = s_back;
		s_full = true;
		return APPS_STAY;
	}
	if (k == KEY_ACT_EXIT) {
		if (s_view == V_CHAT)
			return APPS_EXIT;
		if (s_view == V_PRIV)
			W->edit[0] = 0;                     // begun for one: not for all
		s_view = s_view == V_KEYS ? V_PRIV : s_view == V_PRIV ? V_PEERS : V_CHAT;
		s_scroll = 0;
		s_note = 0;
		s_full = true;
		return APPS_STAY;
	}
	if (gBtRaw.acl != acl)
		return APPS_STAY;
	s_note = 0;
	s_back = s_view;
	if (s_view == V_PEERS) {
		if (k == KEY_ACT_UP && s_sel)
			s_sel--;
		else if (k == KEY_ACT_DOWN && s_sel + 1 < s_peers)
			s_sel++;
		else if ((k == KEY_ACT_MENU || k == KEY_1) && s_sel < s_peers) {
			memcpy(W->with, W->peer[s_sel].id, 8);
			W->edit[0] = 0;
			s_view = V_PRIV;
			s_scroll = 0;
			s_full = true;
		}
		return APPS_STAY;
	}
	if (s_view == V_PRIV && k == KEY_2) {
		s_view = V_KEYS;
		s_full = true;
		return APPS_STAY;
	}
	if (s_view == V_KEYS || (s_view == V_PRIV && k != KEY_1 && k != KEY_ACT_MENU && k != KEY_ACT_UP && k != KEY_ACT_DOWN))
		return APPS_STAY;
	if (k == KEY_1 || k == KEY_ACT_MENU) {
		s_view = V_WRITE;
		TEXT_Start(&s_te, W->edit, TYPED, TEXT_FREE);
	} else if (k == KEY_2) {
		s_view = V_PEERS;
		s_sel = 0;
	} else if (k == KEY_3) {
		s_view = V_NICK;
		Put(W->edit, gRadioName);
		TEXT_Start(&s_te, W->edit, NICK, TEXT_NAME);
	} else if (k == KEY_0)
		s_msgs = s_scroll = 0;
	else if (k == KEY_9) {
		s_ends = !s_ends;
		s_note = s_ends ? "EXIT ENDS IT" : "ON AFTER EXIT";
	} else if (k == KEY_ACT_UP && s_scroll < 60)
		s_scroll++;
	else if (k == KEY_ACT_DOWN && s_scroll)
		s_scroll--;
	s_full = s_view != s_back;
	return APPS_STAY;
}

static constexpr unsigned COLS = 21;
static const uint16_t COLORS[OWN + 1] = { COLOR_INFO, COLOR_WARN, COLOR_RX, RGB565(255, 130, 220), RGB565(255, 140, 40), RGB565(190, 150, 255), COLOR_TEXT, COLOR_DIM };
static void draw_chat()
{
	static const char *const MARK[] = { "", "", "", " ~", " -", " +", " ++", " !" };
	char b[COLS + 1], *o;
	int row = 8, skip = s_scroll;

	for (int m = 0; m < s_msgs && row >= 0; m++) {
		const Msg *e = &W->msg[m];
		if (s_view == V_PRIV && (!e->kind || !same(e->id, W->with, 8)))
			continue;
		char who[NICK + 2], *q = who;
		if (e->kind)
			*q++ = e->kind > M_NEW ? '>' : '*';
		Put(q, e->who);
		const char *mark = MARK[e->kind];
		unsigned w = long_of(who), t = w + 2u + long_of(e->text), all = t + long_of(mark), lines = (all + COLS - 1u) / COLS;
		for (int l = (int)lines - 1; l >= 0 && row >= 0; l--) {
			unsigned n = 0;
			if (skip) {
				skip--;
				continue;
			}
			for (unsigned i = (unsigned)l * COLS; n < COLS && i < all; i++)
				b[n++] = i < w ? who[i] : i == w ? ':' : i == w + 1u ? ' ' : i < t ? e->text[i - w - 2u] : mark[i - t];
			b[n] = 0;
			Print(row--, b, e->kind == M_FAILED ? COLOR_WARN : COLORS[e->color]);
		}
	}
	while (row >= 0)
		Print(row--, "", COLOR_TEXT);
	if (s_note) {
		Print(9, s_note, COLOR_WARN);
		return;
	}
	if (s_view == V_PRIV) {
		bool on = chat_of(W->with) != 0;
		Print(9, on ? "PRIVATE  2 KEYS" : hs_of(W->with) ? "AGREEING ON KEYS" : "1 WRITE, PRIVATELY", on ? COLOR_RX : COLOR_DIM);
		return;
	}
	int n = 0, ready = 0;
	for (int i = 0; i < LINKS; i++) {
		n += L[i].up;
		ready += L[i].up && L[i].sub;
	}
	if (!n)
		Put(b, s_try ? "CONNECTING..." : "LOOKING FOR OTHERS");
	else if (!ready)
		Put(b, "CONNECTED...");
	else {
		o = Put(PutInt(b, ready), ready > 1 ? " LINKS " : " LINK ");
		o = Put(PutInt(o, s_peers), " HERE");
		if (!s_msgs)
			Put(o, " 1 TALK");
		else if (s_bad)
			PutInt(Put(o, " BAD "), s_bad % 1000);
	}
	Print(9, b, ready ? COLOR_RX : COLOR_DIM);
}

static void draw()
{
	char b[COLS + 1], *o;

	if (s_full)
		Clear("BITCHAT", s_view == V_PEERS ? "WHO" : s_view == V_NICK ? "NAME" : s_view == V_WRITE ? "WRITE" : s_view == V_PRIV ? "PRIVATE" : s_view == V_KEYS ? "KEYS" : "");
	s_full = false;
	if (gBtRaw.acl != acl) {                    // nothing to show but why
		UI_PrintString("NO BLUETOOTH IN THIS", 2, 40, COLOR_WARN, COLOR_BG, 1);
		UI_PrintString("SYSTEM", 2, 51, COLOR_WARN, COLOR_BG, 1);
	} else if (s_view == V_CHAT || s_view == V_PRIV)
		draw_chat();
	else if (s_view == V_PEERS) {
		for (int i = 0; i < PEERS; i++)
			if (i < s_peers) {
				b[0] = i == s_sel ? '>' : ' ';
				b[1] = chat_of(W->peer[i].id) ? '*' : ' ';
				Put(b + 2, W->peer[i].nick);
				Print(i, b, i == s_sel ? COLOR_WARN : COLOR_TEXT);
			} else
				Print(i, i ? "" : "NOBODY YET", COLOR_DIM);
	} else if (s_view == V_KEYS) {              // to compare with what the other one shows
		const Chat *c = chat_of(W->with);
		uint8_t own[32];
		CRYPT_Sha256(own, W->noise, 32, 0, 0);
		for (int i = 0; i < 2; i++) {
			const uint8_t *h = i ? own : c ? c->print : 0;
			Print(5 * i, i ? "OURS" : c ? "THEIRS" : "NOT AGREED ON YET", COLOR_DIM);
			for (int r = 0; r < 4 && h; r++) {
				for (int k = 0; k < 4; k++) {
					UI_FormatHex(b + 5 * k, (u32)h[8 * r + 2 * k] << 8 | h[8 * r + 2 * k + 1], 4);
					b[5 * k + 4] = k < 3 ? ' ' : 0;
				}
				Print(5 * i + 1 + r, b, COLOR_TEXT);
			}
		}
	} else {
		const char *t = s_te.buf;
		unsigned n = long_of(t);
		for (int i = 0; i < 3; i++) {
			unsigned k = 0;
			for (unsigned j = (unsigned)i * COLS; k < COLS && j <= n; j++)
				b[k++] = j < n ? t[j] : '_';
			b[k] = 0;
			Print(1 + i, b, COLOR_TEXT);
		}
		o = Put(b, "FOR ");
		name_of(o, W->with);
		Print(8, s_view == V_NICK ? "THE RADIO'S NAME" : s_back == V_PRIV ? b : "EVERYONE CAN READ IT", s_back == V_PRIV ? COLOR_RX : COLOR_DIM);
		Print(9, TEXT_ModeName(&s_te), COLOR_WARN);
	}
}

static void work()
{
	if (gBtRaw.acl == acl) {
		receive();
		search();
		for (Link *l = L; l < L + LINKS; l++) {   // linked: here. A phone doesn't say so again while it is
			Peer *e = l->up && l->known ? find(l->id) : 0;
			if (e)
				e->ms = gAppsUptimeMs;
		}
		for (int i = 0; i < s_peers; i++)       // gone without a word
			if (gAppsUptimeMs - W->peer[i].ms > 120000u) {
				for (int k = i; k + 1 < s_peers; k++)
					W->peer[k] = W->peer[k + 1];
				s_peers--;
				s_dirty = true;
				break;
			}
		if ((int32_t)(gAppsUptimeMs - s_ann) >= 0) {
			s_ann = gAppsUptimeMs + 3000u;      // if it can't go now
			announce();
		}
		errands();
		if (s_sel && s_sel >= s_peers)
			s_sel--;
		pump();
	}
}

static void behind(bool run)
{
	if (!run)
		bt_off();
	else if (gBtRaw.acl != acl)
		bt_on();
	else
		work();
}

static AppsResult_t tick(bool full)
{
	if (full)
		s_full = true;
	if (s_runs)                                 // it had to let go of Bluetooth in the background
		behind(true);
	else
		work();
	for (int i = s_msgs - 1; i >= 0 && gBtRaw.acl == acl; i--) {   // on the screen: read
		Msg *m = &W->msg[i];
		Chat *c;
		if (m->kind == M_NEW && (s_view == V_CHAT || (s_view == V_PRIV && same(m->id, W->with, 8)))) {
			c = chat_of(m->id);
			if (c)
				(void)c->send(P_READ, m->ref, REF, 0, 0);
			m->kind = M_IN;
		}
	}
	if (s_dirty || s_full) {
		draw();
		s_dirty = false;
	}
	return APPS_STAY;
}

#pragma clang attribute pop

USER_APP("BITCHAT", enter, key, tick, leave, "1  WRITE TO ALL\n2  WHO IS HERE\n3  YOUR NAME\n9  ON AFTER EXIT\n0  CLEAR\nUP/DN  SCROLL\nMENU  WRITE/CHAT\nEXIT  BACK/LEAVE\nA STAR IS PRIVATE\n> YOUR OWN NAME\n- SENT + CAME\n++ READ\n~ WAITS ! NO ANSWER");
