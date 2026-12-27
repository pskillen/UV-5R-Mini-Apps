// BITCHAT: its packets, who is there, what is passed on.
#include "bitchat.hpp"

static uint8_t s_seen, s_passed, s_colors;
static u64     s_last;

unsigned long_of(const char *s)
{
	unsigned n = 0;

	while (s[n])
		n++;
	return n;
}


static unsigned header(const uint8_t *p) { return p[0] == 2 ? 24u : 22u; }   // with the sender

// a packet's length from its first n bytes, 0: not known yet, -1: none of ours
int whole(const uint8_t *p, unsigned n)
{
	u32 len, add;

	if (n && p[0] != 1 && p[0] != 2)
		return -1;
	if (n < 22 || n < header(p))
		return 0;
	len = p[0] == 2 ? (u32)p[12] << 24 | (u32)p[13] << 16 | (u32)p[14] << 8 | p[15] : (u32)p[12] << 8 | p[13];
	add = header(p) + (p[11] & F_TO ? 8 : 0) + (p[11] & F_SIGNED ? 64 : 0);
	if (p[0] == 2 && p[11] & F_ROUTE) {
		unsigned at = header(p) + (p[11] & F_TO ? 8 : 0);
		if (n <= at)
			return 0;
		add += 1u + 8u * p[at];
	}
	return len > PKT - 256u || len + add > PKT - 256u ? -1 : (int)(len + add);
}

static u64 stamp(const uint8_t *p)
{
	u64 v = 0;

	for (int i = 0; i < 8; i++)
		v = v << 8 | p[3 + i];
	return v;
}

u64 now() { return s_time + (gAppsUptimeMs - s_time_at); }

// what is signed: the packet without its signature, the ttl 0, padded to the next 256 bytes
static unsigned to_sign(uint8_t *p, unsigned n)
{
	unsigned to = (n + 255u) / 256u * 256u;

	p[2] = 0;
	p[11] &= (uint8_t)~(F_SIGNED | F_RSR);
	memset(p + n, (int)(to - n), to - n);
	return to;
}

bool same(const uint8_t *a, const uint8_t *b, unsigned n)
{
	while (n && *a == *b) {
		a++;
		b++;
		n--;
	}
	return !n;
}

Peer *find(const uint8_t *id)
{
	for (int i = 0; i < s_peers; i++)
		if (same(W->peer[i].id, id, 8))
			return &W->peer[i];
	return 0;
}

void text_of(char *to, const uint8_t *p, unsigned n, unsigned max)
{
	unsigned k = 0;

	for (unsigned i = 0; i < n && k < max; i++)
		if (p[i] < 0x80u)
			to[k++] = p[i] < ' ' ? ' ' : (char)p[i];
		else if ((p[i] == 0xC3u) && i + 1u < n && (p[i + 1u] & 0xC0u) == 0x80u)
			to[k++] = (char)(p[++i] + 0x40u);       // U+00C0..U+00FF, the accented letters: one Latin-1 byte, as the system draws
		else if (p[i] >= 0xC0u)                 // a letter the radio doesn't have
			to[k++] = '?';
	to[k] = 0;
}

Msg *add(const char *who)
{
	for (int i = MSGS - 1; i; i--)
		W->msg[i] = W->msg[i - 1];
	if (s_msgs < MSGS)
		s_msgs++;
	memset(&W->msg[0], 0, sizeof W->msg[0]);
	Put(W->msg[0].who, who);
	int c = -1;                                 // a colour of their own, the same for all they say
	for (int i = 1; i < s_msgs && c < 0; i++)
		if (W->msg[i].kind <= M_NEW && same((const uint8_t *)W->msg[i].who, (const uint8_t *)who, long_of(who) + 1u))
			c = W->msg[i].color;
	W->msg[0].color = (uint8_t)(c < 0 ? s_colors++ % OWN : c);
	s_scroll = 0;
	s_dirty = true;
	return &W->msg[0];
}

int compare(const uint8_t *a, const uint8_t *b)
{
	for (int i = 0; i < 8; i++)
		if (a[i] != b[i])
			return a[i] - b[i];
	return 0;
}

static void announced(const uint8_t *p, unsigned n, const uint8_t *id, u64 at, uint8_t *pkt, unsigned len, const uint8_t *sig, uint8_t ttl)
{
	const uint8_t *nick = 0, *noise = 0, *key = 0;
	unsigned nick_n = 0;
	uint8_t h[32];
	Peer *e;

	for (unsigned i = 0; i + 2 <= n; i += 2u + p[i + 1]) {
		if (i + 2u + p[i + 1] > n)
			return;
		if (p[i] == 1) {
			nick = p + i + 2;
			nick_n = p[i + 1];
		} else if (p[i] == 2 && p[i + 1] == 32)
			noise = p + i + 2;
		else if (p[i] == 3 && p[i + 1] == 32)
			key = p + i + 2;
	}
	if (!nick || !noise || !key || !sig)
		return;
	CRYPT_Sha256(h, noise, 32, 0, 0);
	e = find(id);
	if (!same(h, id, 8) || (e && !same(e->key, key, 32)) || !CRYPT_EdCheck(&W->c, pkt, to_sign(pkt, len), sig, key)) {
		s_bad++;
		return;
	}
	if (at > now()) {                           // the radio has no clock: the latest anybody says
		if (at > now() + 60000u)                // who we are, again: phones don't take what is old
			s_ann = gAppsUptimeMs;
		s_time = at;
		s_time_at = gAppsUptimeMs;
	}
	if (ttl == 7) {                             // it is at the other end of this link
		memcpy(s_l->id, id, 8);
		s_l->known = true;
		for (Link *l = L; l < L + LINKS; l++)
			if (l != s_l && l->up && l->known && same(l->id, id, 8)) {   // twice: one is enough
				Link *o = s_l->out ? s_l : l;
				// two radios: the one with the lower id takes its own back, or both would
				if (o->out && !(o->radio && compare(W->id, id) > 0))
					o->off(300000);
				break;
			}
	}
	if (!e) {
		if (s_peers == PEERS) {                 // the one longest here goes
			for (int i = 1; i < PEERS; i++)
				W->peer[i - 1] = W->peer[i];
			s_peers--;
		}
		e = &W->peer[s_peers++];
		memcpy(e->id, id, 8);
		memcpy(e->key, key, 32);
		s_ann = gAppsUptimeMs;                  // say who we are
	}
	e->ms = gAppsUptimeMs;
	text_of(e->nick, nick, nick_n, NICK);
	s_dirty = true;
}

bool linked()
{
	for (int i = 0; i < LINKS; i++)
		if (L[i].up && L[i].sub)
			return true;
	return false;
}

// the start of a packet of ours
static void head(uint8_t type, unsigned n)
{
	uint8_t *p = W->out;
	u64 t = now();

	if (t <= s_last)                            // never the same time twice
		t = s_last + 1u;
	s_last = t;
	p[0] = 1;
	p[1] = type;
	p[2] = 7;                                   // ttl
	for (int i = 0; i < 8; i++)
		p[3 + i] = (uint8_t)(t >> (56 - 8 * i));
	p[11] = 0;
	p[12] = (uint8_t)(n >> 8);
	p[13] = (uint8_t)n;
	memcpy(p + 14, W->id, 8);
}

// one of ours for everybody: signed, then to all links
bool send(uint8_t type, const uint8_t *body, unsigned n)
{
	uint8_t *p = W->out, sig[64];
	unsigned len = 22u + n;
	bool any = false;

	if (!linked())
		return false;
	head(type, n);
	memcpy(p + 22, body, n);
	CRYPT_EdSign(&W->c, p, to_sign(p, len), W->secret, W->pub, sig);
	p[2] = 7;
	p[11] = F_SIGNED;
	memcpy(p + len, sig, 64);
	for (Link *l = L; l < L + LINKS; l++)
		any = l->tell(p, len + 64u) || any;
	return any;
}

// one of ours for id, its n bytes at W->out + 30: not signed, what is in it is. Filled up to 256 bytes like the phones', where that
// is still one piece: its length says nothing then
bool direct(uint8_t type, const uint8_t *id, unsigned n)
{
	uint8_t *p = W->out;
	unsigned len = 30u + n;
	bool any = false;

	head(type, n);
	p[11] = F_TO;
	memcpy(p + 22, id, 8);
	if (len < 256)
		memset(p + len, (int)(256u - len), 256u - len);
	for (Link *l = L; l < L + LINKS; l++)
		any = l->tell(p, len < 256 && l->mtu >= 259 && type != T_PONG ? 256 : len) || any;
	return any;
}

void announce()
{
	uint8_t b[2 + NICK + 34 + 34];
	unsigned n = 0;

	while (gRadioName[n]) {
		b[2 + n] = (uint8_t)gRadioName[n];
		n++;
	}
	b[0] = 1;
	b[1] = (uint8_t)n;
	n += 2;
	b[n++] = 2;
	b[n++] = 32;
	memcpy(b + n, W->noise, 32);
	n += 32;
	b[n++] = 3;
	b[n++] = 32;
	memcpy(b + n, W->pub, 32);
	if (send(T_ANNOUNCE, b, n + 32))
		s_ann = gAppsUptimeMs + ANN_MS;
}

// a piece of a packet. true: that was the last, the whole one is in W->in
static bool piece(const uint8_t *id, const uint8_t *p, unsigned n, uint8_t ttl)
{
	Fragment *f;
	unsigned no, all;

	if (n < 14 || p[12] == T_PIECE)
		return false;
	no = (unsigned)p[8] << 8 | p[9];
	all = (unsigned)p[10] << 8 | p[11];
	n -= 13;
	if (all < 1 || all > 16 || no >= all || n > FRAG)
		return false;
	f = slot(W->frag, p);
	if (!f) {
		f = take(W->frag, p);
		f->on = (uint8_t)all;
		memcpy(f->who, id, 8);
	}
	f->ms = gAppsUptimeMs;
	if (f->on != all || !same(f->who, id, 8) || f->got >> no & 1u)
		return false;
	if (no + 1u == all) {                       // the last is the shorter one: at the end until the others are there
		f->last = (uint16_t)n;
		memcpy(f->b + FRAG - n, p + 13, n);
	} else {
		if (!f->size)
			f->size = (uint16_t)n;
		if (f->size == n && (no + 1u) * n <= FRAG)
			memcpy(f->b + no * n, p + 13, n);
	}
	if ((no + 1u < all && f->size != n) || (all - 1u) * f->size + f->last > FRAG) {
		f->on = 0;
		return false;
	}
	f->got |= (uint16_t)(1u << no);
	if (f->got != (1u << all) - 1u)
		return false;
	n = (all - 1u) * f->size;
	memcpy(W->in, f->b, n);
	memcpy(W->in + n, f->b + FRAG - f->last, f->last);
	n += f->last;
	f->on = 0;
	int k = whole(W->in, n);
	if (k <= 0 || (unsigned)k > n || W->in[1] == T_PIECE)
		return false;
	W->in_n = (uint16_t)k;
	W->in[2] = ttl;
	return true;
}

// true: it was the last piece of one, which is to be read now. inner: that one, which isn't passed on
static bool packet_(bool inner)
{
	uint8_t *p = W->in, *body = p + header(p), flags = p[11], type = p[1], ttl = p[2], id[8], sig[64];
	unsigned n, len = W->in_n - (flags & F_SIGNED ? 64u : 0u);
	u32 tag = 0x811C9DC5u;
	bool mine;
	Peer *e;

	memcpy(id, p + header(p) - 8, 8);
	for (unsigned i = 0; i < W->in_n; i++)      // one that came already, on another link: that's all. All but the ttl and the mark of
		tag = (tag ^ (i == 2 ? 0u : i == 11 ? p[i] & ~F_RSR : p[i])) * 0x01000193u;   // an answer to a sync request, which change on the way
	for (unsigned i = 0; i < sizeof W->passed / sizeof W->passed[0]; i++)
		if (W->passed[i] == tag)
			return false;
	W->passed[s_passed++ % (sizeof W->passed / sizeof W->passed[0])] = tag;
	if (same(id, W->id, 8))
		return false;
	mine = flags & F_TO && same(body, W->id, 8);
	if (!inner && ttl > 1 && !mine) {   // the others' turn
		p[2]--;
		for (Link *l = L; l < L + LINKS; l++)
			if (l != s_l)
				(void)l->tell(p, W->in_n);
		p[2] = ttl;
	}
	if (!type || (type > T_LEAVE && type != T_PIECE && (!mine || (type != T_HANDS && type != T_SECRET && type != T_PING))))
		return false;
	if (flags & F_TO) {                         // to everybody is eight times FF
		for (int i = 0; i < 8; i++)
			if (body[i] != 0xFF && (!mine || type <= T_LEAVE))
				return false;
		body += 8;
	}
	if (p[0] == 2 && flags & F_ROUTE)
		body += 1u + 8u * body[0];
	if (body > p + len)
		return false;
	n = (unsigned)(p + len - body);
	if (flags & F_SIGNED)
		memcpy(sig, p + len, 64);
	tag = type;                                 // of whom and when
	for (unsigned i = 3; i < header(p); i++)
		if (i < 11 || i >= header(p) - 8u)
			tag = (tag ^ p[i]) * 0x01000193u;
	for (unsigned i = 0; i < sizeof W->seen / sizeof W->seen[0]; i++)
		if (type <= T_LEAVE && W->seen[i] == tag)
			return false;
	if (flags & F_PACKED) {
		int k, skip = p[0] == 2 ? 4 : 2;
		k = n > (unsigned)skip ? inflate(body + skip, n - (unsigned)skip) : -1;
		if (k < 0) {
			s_bad++;
			return false;
		}
		body = W->plain;
		n = (unsigned)k;
	}
	if (type == T_PIECE)
		return !inner && piece(id, body, n, ttl);
	if (type > T_LEAVE) {
		if (type == T_PING && n >= 9) {
			memcpy(W->out + 30, body, 8);
			W->out[38] = 7;
			(void)direct(T_PONG, id, 9);
		} else if (type == T_HANDS)
			shake(id, body, n);
		else if (type == T_SECRET)
			whisper(id, body, n);
		return false;
	}
	// the signature is over the bytes as they came, padded behind: the body stays where it is
	if (type == T_ANNOUNCE)
		announced(body, n, id, stamp(p), p, len, flags & F_SIGNED ? sig : 0, ttl);
	else {
		char who[NICK + 1];
		e = find(id);
		name_of(who, id);
		if (e && (!(flags & F_SIGNED) || !CRYPT_EdCheck(&W->c, p, to_sign(p, len), sig, e->key))) {
			s_bad++;
			s_dirty = true;
			return false;
		}
		if (e)
			e->ms = gAppsUptimeMs;
		if (type == T_LEAVE) {
			if (e) {
				for (Peer *q = e; q + 1 < W->peer + s_peers; q++)
					*q = q[1];
				s_peers--;
				s_dirty = true;
			}
			return false;
		}
		text_of(add(who)->text, body, n, SAY);
		APP_Notify();
		RADIO_Beep(1200, 60);
	}
	W->seen[s_seen++ % (sizeof W->seen / sizeof W->seen[0])] = tag;
	return false;
}

void packet()
{
	if (packet_(false))
		(void)packet_(true);
}

#pragma clang attribute pop
