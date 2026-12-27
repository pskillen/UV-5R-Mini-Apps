// See sstv_ble.h. A GATT server of the app's own through gBtRaw (bt/bt.h), beside the system's serial link; the way of doing it
// (packets copied in the controller's call, answered in the tick, four packets under way) is that of TNC BLE.
//
// ATT MTU 23, so everything fits one packet of 27 bytes. No pairing: the service only gives out a picture that was sent on the
// air, and takes nothing.
#include <stddef.h>
#include "app/userapp.h"
#include "app/scratch.h"
#include "bt/bt.h"
#include "sstv_ble.h"
#include "sstv_proto.h"

#define MTU      23u
#define L2_MAX   (4u + MTU + 8u)     // an L2CAP frame with its header; longer ones are not for us
#define IN_RING  512u                // the controller's calls to the tick
#define ANSWERS  6u
#define UNDERWAY (s_fast ? 6u : 4u)  // packets in the controller, which has room for 8; the serial link has 6 (docs/BLUETOOTH.md)
#define FRAMES   96u                 // queued: 9 pairs of format 2 (2.8 s of Robot 36, 4.8 s of PD120)
#define SHALLOW  16u                 // 3 rows of format 0, whose picture is kept where the other slots are

enum { IN_FIRST = 1, IN_MORE, IN_UP, IN_DOWN };
enum { H_GAP = 1, H_NAME_DECL, H_NAME, H_SVC, H_TX_DECL, H_TX, H_CCCD, H_RX_DECL, H_RX, H_LAST = H_RX };

typedef struct { uint8_t n, type, b[SSTV_WIRE_MAX]; } Slot_t;
typedef struct {
	// written in the controller's calls
	volatile uint16_t w, done, handle;
	volatile uint8_t  lost, taken;       // taken: a link is ours
	uint8_t  ring[IN_RING];
	// the tick's
	volatile uint16_t r;
	uint8_t  l2[L2_MAX], l2_n;
	bool     skip;                       // the frame under way was too long
	uint8_t  ans[ANSWERS][L2_MAX], ans_n;   // whole L2CAP frames
	uint16_t sent;
	uint32_t sent_ms, dropped;
	bool     up, listens, joined, seen;
	uint8_t  asked;                      // the interval asked for: 0 none yet, 1 slow, 2 fast
	uint8_t  order[FRAMES], n;           // the queue: slots by age
	uint8_t  spare[FRAMES], spares;
	uint8_t  at;                         // bytes of the first one sent already
	Slot_t   slot[FRAMES];
} Ble_t;
_Static_assert(sizeof(Ble_t) <= SCRATCH_LEN && offsetof(Ble_t, slot) + SHALLOW * sizeof(Slot_t) + BLE_KEEP <= SCRATCH_LEN, "the scratch RAM is 16 KB");

static Ble_t *s_b;
static bool   s_fast, s_deep;

#define UUID(n) 0x2F, 0xCA, 0xA8, 0xC1, 0x3D, 0x01, 0xBB, 0x8B, 0xB7, 0x43, 0xCF, 0x9B, n, 0x00, 0x00, 0x00   // SSTV_UUID_, backwards
#define NAME 'U', 'V', '5', 'R', ' ', 'S', 'S', 'T', 'V'
static const uint8_t ADV[] = { 2, 0x01, 0x06, 17, 0x07, UUID(1), 9, 0x09, 'U', 'V', '5', 'R', 'S', 'S', 'T', 'V' };
_Static_assert(sizeof ADV <= 31, "advertising data is 31 bytes at most");
static const uint8_t V_GAP[]  = { 0x00, 0x18 };
static const uint8_t V_NAMED[] = { 0x02, H_NAME, 0, 0x00, 0x2A };
static const uint8_t V_NAME[] = { NAME };
static const uint8_t V_SVC[]  = { UUID(1) };
static const uint8_t V_TXD[]  = { 0x10, H_TX, 0, UUID(2) };       // notify
static const uint8_t V_RXD[]  = { 0x04, H_RX, 0, UUID(3) };       // write without response

typedef struct { uint16_t type; uint8_t n; const uint8_t *v; } Attr_t;   // type 0: the 16 bytes at v, and not readable
static const Attr_t ATTR[H_LAST] = {
	{ 0x2800, sizeof V_GAP, V_GAP }, { 0x2803, sizeof V_NAMED, V_NAMED }, { 0x2A00, sizeof V_NAME, V_NAME },
	{ 0x2800, sizeof V_SVC, V_SVC }, { 0x2803, sizeof V_TXD, V_TXD }, { 0, 16, V_TXD + 3 }, { 0x2902, 2, 0 },
	{ 0x2803, sizeof V_RXD, V_RXD }, { 0, 16, V_RXD + 3 },
};

/* ------------------------------------------------------------------ inside the controller's calls: only copy */
static void in(uint8_t kind, uint16_t handle, const uint8_t *p, unsigned n)
{
	Ble_t *b = (Ble_t *)gBtRaw.own;
	uint16_t w;

	if (!b)
		return;
	w = b->w;
	if ((uint16_t)(w - b->r) + n + 4u > IN_RING) {
		b->lost = 1;
		return;
	}
	b->ring[w++ % IN_RING] = kind;
	b->ring[w++ % IN_RING] = (uint8_t)n;
	b->ring[w++ % IN_RING] = (uint8_t)handle;
	b->ring[w++ % IN_RING] = (uint8_t)(handle >> 8);
	while (n--)
		b->ring[w++ % IN_RING] = *p++;
	b->w = w;
}

static uint16_t handle_at(const uint8_t *p) { return (uint16_t)((p[0] | p[1] << 8) & 0x0FFF); }

static bool on_acl(const uint8_t *p, uint16_t size)
{
	unsigned n = size < 4u ? 0u : (unsigned)(p[2] | p[3] << 8);

	if (n && n + 4u <= size && n < 256u)
		in((p[1] & 0x30u) == 0x10u ? IN_MORE : IN_FIRST, handle_at(p), p + 4, n);
	return true;
}

static bool on_event(const uint8_t *p, uint16_t n)       // true: it was about our link
{
	Ble_t *b = (Ble_t *)gBtRaw.own;

	if (!b || n < 3u)
		return false;
	if (p[0] == 0x3E && p[2] == 0x01 && n >= 14u) {      // LE Connection Complete, from our advertising
		if (!p[3] && !b->taken) {
			b->handle = handle_at(p + 4);
			b->done = 0;
			b->taken = 1;
			in(IN_UP, b->handle, 0, 0);
		}
		return true;
	}
	if (!b->taken)
		return false;
	if (p[0] == 0x13) {                                  // Number Of Completed Packets
		bool ours = false;
		for (unsigned i = 0; i < p[2] && 7u + 4u * i <= n; i++)
			if (handle_at(p + 3 + 4u * i) == b->handle) {
				b->done = (uint16_t)(b->done + (p[5u + 4u * i] | p[6u + 4u * i] << 8));
				ours = true;
			}
		return ours;
	}
	if (p[0] == 0x05 && n >= 6u) {                       // Disconnection Complete
		if (handle_at(p + 3) != b->handle)
			return false;
		in(IN_DOWN, b->handle, 0, 0);
		return true;
	}
	if (p[0] == 0x3E && n >= 6u && (p[2] == 0x03 || p[2] == 0x04))   // connection update, features
		return handle_at(p + 4) == b->handle;
	if (n >= 5u && ((p[0] == 0x3E && p[2] == 0x07) || p[0] == 0x08 || p[0] == 0x30))   // data length, encryption
		return handle_at(p + 3) == b->handle;
	return false;
}

/* ------------------------------------------------------------------ the answers */
static void answer(uint8_t cid, const uint8_t *p, unsigned n)
{
	uint8_t *f;

	if (s_b->ans_n == ANSWERS || n + 4u > L2_MAX)
		return;
	f = s_b->ans[s_b->ans_n++];
	f[0] = (uint8_t)n;
	f[1] = 0;
	f[2] = cid;
	f[3] = 0;
	memcpy(f + 4, p, n);
}

static void refuse(uint8_t op, unsigned h, uint8_t why)
{
	const uint8_t e[5] = { 0x01, op, (uint8_t)h, (uint8_t)(h >> 8), why };

	answer(4, e, sizeof e);
}

static bool same(const uint8_t *a, const uint8_t *b, unsigned n)
{
	while (n--)
		if (*a++ != *b++)
			return false;
	return true;
}

static bool is_type(const Attr_t *a, const uint8_t *t, unsigned n)   // n: 2 or 16 bytes of type
{
	return n == 2u ? a->type == (t[0] | t[1] << 8) && a->type : !a->type && same(a->v, t, 16);
}

static unsigned value(unsigned h, uint8_t *o, unsigned from, unsigned most)   // of a readable one, from a place on
{
	const Attr_t *a = &ATTR[h - 1u];
	const uint8_t cccd[2] = { s_b->listens, 0 }, *v = h == H_CCCD ? cccd : a->v;
	unsigned n = 0;

	for (; from + n < a->n && n < most; n++)
		o[n] = v[from + n];
	return n;
}

static uint8_t end_of(unsigned h) { return h < H_SVC ? H_NAME : H_LAST; }   // a service's last handle

static void att(const uint8_t *p, unsigned n)
{
	uint8_t o[MTU], op = p[0];
	unsigned a = n >= 3u ? (unsigned)(p[1] | p[2] << 8) : 0u, z = n >= 5u ? (unsigned)(p[3] | p[4] << 8) : 0u, k = 2;

	o[0] = (uint8_t)(op + 1u);
	switch (op) {
	case 0x02:                               // Exchange MTU
		o[1] = MTU;
		o[2] = 0;
		answer(4, o, 3);
		return;
	case 0x04:                               // Find Information
	case 0x06:                               // Find By Type Value
	case 0x08:                               // Read By Type
	case 0x10:                               // Read By Group Type
		if (n < (op == 0x04 ? 5u : 7u) || !a || a > z) {
			refuse(op, a, n < 5u ? 0x04 : 0x01);
			return;
		}
		if (op == 0x06)
			k = 1;
		if (op == 0x10 && (n != 7u || !is_type(&ATTR[0], p + 5, 2))) {
			refuse(op, a, 0x10);             // only primary services are groups
			return;
		}
		if (op == 0x08 && n != 7u && n != 21u) {
			refuse(op, a, 0x04);
			return;
		}
		for (unsigned h = a; h <= z && h <= H_LAST; h++) {
			const Attr_t *t = &ATTR[h - 1u];
			unsigned item, size;             // the item's length, all of one answer alike
			if (op == 0x04) {
				size = t->type ? 2u : 16u;
				item = 2u + size;
				if ((k > 2u && o[1] != (t->type ? 1 : 2)) || k + item > MTU)
					break;
				o[1] = t->type ? 1 : 2;
				o[k] = (uint8_t)h;
				o[k + 1u] = 0;
				if (t->type) {
					o[k + 2u] = (uint8_t)t->type;
					o[k + 3u] = (uint8_t)(t->type >> 8);
				} else
					memcpy(o + k + 2u, t->v, 16);
				k += item;
			} else if (op == 0x06) {
				if (!is_type(t, p + 5, 2) || t->type != 0x2800 || t->n != n - 7u || !same(t->v, p + 7, t->n))
					continue;
				if (k + 4u > MTU)
					break;
				o[k++] = (uint8_t)h;
				o[k++] = 0;
				o[k++] = end_of(h);
				o[k++] = 0;
			} else {
				unsigned head = op == 0x10 ? 4u : 2u;
				if (!is_type(t, p + 5, n - 5u))
					continue;
				if (!t->type) {              // our two values are not for reading
					if (k == 2u) {
						refuse(op, h, 0x02);
						return;
					}
					break;
				}
				size = t->n > MTU - 2u - head ? MTU - 2u - head : t->n;
				item = head + size;
				if ((k > 2u && o[1] != item) || k + item > MTU)
					break;
				o[1] = (uint8_t)item;
				o[k] = (uint8_t)h;
				o[k + 1u] = 0;
				if (op == 0x10) {
					o[k + 2u] = end_of(h);
					o[k + 3u] = 0;
				}
				value(h, o + k + head, 0, size);
				k += item;
			}
		}
		if (k <= 2u)
			refuse(op, a, 0x0A);             // not found: how every search ends
		else
			answer(4, o, k);
		return;
	case 0x0A:                               // Read
	case 0x0C:                               // Read Blob
		if (n < (op == 0x0C ? 5u : 3u) || !a || a > H_LAST)
			refuse(op, a, 0x01);
		else if (!ATTR[a - 1u].type)
			refuse(op, a, 0x02);
		else if (op == 0x0C && z > ATTR[a - 1u].n)
			refuse(op, a, 0x07);
		else
			answer(4, o, 1u + value(a, o + 1, op == 0x0C ? z : 0u, MTU - 1u));
		return;
	case 0x12:                               // Write Request
	case 0x52:                               // Write Command
		if (a == H_CCCD && n >= 4u) {
			bool was = s_b->listens;
			s_b->listens = p[3] & 1u;
			if (s_b->listens && !was)
				s_b->joined = true;
		} else if (a != H_RX) {              // what is written to RX is not used in version 0
			if (op == 0x12)
				refuse(op, a, a && a <= H_LAST ? 0x03 : 0x01);
			return;
		}
		if (op == 0x12)
			answer(4, o, 1);
		return;
	default:
		if (!(op & 0x41u))                   // a request we don't have; commands and answers need none
			refuse(op, 0, 0x06);
	}
}

static void l2cap(const uint8_t *f, unsigned n)
{
	const uint8_t *p = f + 4;

	if (!n || f[3])
		return;
	if (f[2] == 4)
		att(p, n);
	else if (f[2] == 6 && p[0] == 0x01) {    // SMP: pairing not supported
		const uint8_t no[2] = { 0x05, 0x05 };
		answer(6, no, sizeof no);
	} else if (f[2] == 5 && n >= 4u && !(p[0] & 1u)) {   // signalling: command not understood
		const uint8_t no[6] = { 0x01, p[1], 2, 0, 0, 0 };
		answer(5, no, sizeof no);
	}
}

/* ------------------------------------------------------------------ the queue */
static void queue_clear(Ble_t *b)
{
	b->n = b->at = 0;
	b->spares = s_deep ? FRAMES : SHALLOW;
	for (unsigned i = 0; i < b->spares; i++)
		b->spare[i] = (uint8_t)i;
}

static void queue_drop(Ble_t *b, unsigned i)
{
	b->spare[b->spares++] = b->order[i];
	b->n--;
	for (; i < b->n; i++)
		b->order[i] = b->order[i + 1u];
}

void BLE_Frame(uint8_t type, const uint8_t *frame, unsigned n)
{
	Ble_t *b = s_b;
	Slot_t *s;

	if (!b || !b->listens || n > SSTV_WIRE_MAX)
		return;
	if (!b->spares) {
		unsigned i = b->at ? 1u : 0u;        // the first one is under way: it stays whole
		while (i < b->n && b->slot[b->order[i]].type != SSTV_T_LINE && b->slot[b->order[i]].type != SSTV_T_STATUS)
			i++;
		b->dropped++;
		if (i == b->n)
			return;
		queue_drop(b, i);
	}
	b->order[b->n] = b->spare[--b->spares];
	s = &b->slot[b->order[b->n++]];
	s->n = (uint8_t)n;
	s->type = type;
	memcpy(s->b, frame, n);
}

static void pump(Ble_t *b)                   // answers first, then the frames, 20 bytes a packet whatever their ends
{
	static uint8_t pkt[4 + L2_MAX];

	while (b->up) {
		unsigned n = 0;
		if ((uint16_t)(b->sent - b->done) >= UNDERWAY) {
			if (SYSTEM_Ms() - b->sent_ms <= 5000u)
				return;
			b->done = b->sent;               // longer than a link lives without the phone (4 s): the controller's word was lost
		}
		if (b->ans_n) {
			n = 4u + b->ans[0][0];
			memcpy(pkt + 4, b->ans[0], n);
			b->ans_n--;
			for (unsigned i = 0; i < b->ans_n; i++)
				memcpy(b->ans[i], b->ans[i + 1u], L2_MAX);
		} else if (b->listens && b->n) {
			while (n < MTU - 3u && b->n) {
				const Slot_t *s = &b->slot[b->order[0]];
				while (n < MTU - 3u && b->at < s->n)
					pkt[11u + n++] = s->b[b->at++];
				if (b->at == s->n) {
					b->at = 0;
					queue_drop(b, 0);
				}
			}
			pkt[4] = (uint8_t)(3u + n);
			pkt[5] = 0;
			pkt[6] = 4;
			pkt[7] = 0;
			pkt[8] = 0x1B;                   // Handle Value Notification
			pkt[9] = H_TX;
			pkt[10] = 0;
			n += 7u;
		} else
			return;
		pkt[0] = (uint8_t)b->handle;
		pkt[1] = (uint8_t)(b->handle >> 8);
		pkt[2] = (uint8_t)n;
		pkt[3] = 0;
		b->sent++;
		b->sent_ms = SYSTEM_Ms();
		(void)le_hci_send_acl_packet(pkt, (uint16_t)(4u + n));
	}
}

/* ------------------------------------------------------------------ the tick */
static void link_up(Ble_t *b)
{
	b->up = true;
	b->listens = b->joined = b->skip = false;
	b->asked = 0;
	b->ans_n = b->l2_n = 0;
	b->sent = b->done;
	queue_clear(b);
}

void BLE_Tick(void)
{
	Ble_t *b = s_b;

	if (!b)
		return;
	while (b->r != b->w) {
		uint16_t r = b->r;
		uint8_t kind = b->ring[r % IN_RING];
		unsigned n = b->ring[(r + 1u) % IN_RING];
		uint16_t h = (uint16_t)(b->ring[(r + 2u) % IN_RING] | b->ring[(r + 3u) % IN_RING] << 8);
		r = (uint16_t)(r + 4u);
		if (kind == IN_UP)
			link_up(b);
		else if (kind == IN_DOWN) {
			b->up = b->listens = b->joined = b->seen = false;
			b->taken = 0;
			queue_clear(b);
		} else if (b->up && h == b->handle) {
			if (kind == IN_FIRST) {
				b->l2_n = 0;
				b->skip = false;
			}
			if (b->skip || b->l2_n + n > L2_MAX)
				b->skip = true;
			else {
				for (unsigned i = 0; i < n; i++)
					b->l2[b->l2_n++] = b->ring[(uint16_t)(r + i) % IN_RING];
				if (b->l2_n >= 4u && b->l2_n >= 4u + b->l2[0] + (b->l2[1] << 8)) {
					b->skip = true;          // what follows is a new frame's
					l2cap(b->l2, b->l2[0]);
				}
			}
		}
		b->r = (uint16_t)(r + n);
	}
	if (b->lost) {
		b->lost = 0;
		b->skip = true;
	}
	if (b->listens && b->asked != (s_fast ? 2u : 1u)) {   // 45 ms: format 2 needs up to 105 packets a second, six at a time make 133.
		const uint8_t lo = s_fast ? 36 : 64, hi = s_fast ? 36 : 80;   // 15 ms cost the wire 4.8 % of its samples; 30 ms are a fifth of
		                                                                 // Robot 36's row, always the same places in it. 80 to 100 ms: format 0 needs about 15
		const uint8_t ask[12] = { 0x12, (uint8_t)(s_fast ? 2 : 1), 8, 0, lo, 0, hi, 0, 0, 0, 400 & 255, 400 >> 8 };
		b->asked = s_fast ? 2 : 1;
		answer(5, ask, sizeof ask);
	}
	if (!b->up && !b->seen)                  // to be found (again)
		b->seen = BT_Raw(true);
	gBtRaw.links = b->up;
	pump(b);
}

/* ------------------------------------------------------------------ on and off */
static void release(void)
{
	gBtRaw.adv = 0;
	gBtRaw.adv_len = 0;
	gBtRaw.ver = 0;
	gBtRaw.addr = 0;
	gBtRaw.links = 0;
	gBtRaw.own = 0;
	s_b = 0;
}

bool BLE_Start(void)
{
	uint32_t len = 0;
	Ble_t *b;

	if (gBtRaw.acl)                          // another app's links
		return false;
	b = (Ble_t *)SCRATCH_Get(&len);
	if (!b || len < sizeof *b)
		return false;
	memset(b, 0, sizeof *b);
	queue_clear(b);
	s_b = b;
	gBtRaw.own = b;
	gBtRaw.adv = ADV;
	gBtRaw.adv_len = sizeof ADV;
	gBtRaw.addr = 1;                         // an address of its own, not the serial link's
	gBtRaw.ver = 1;
	gBtRaw.acl = on_acl;
	gBtRaw.evt = on_event;
	b->seen = BT_Raw(true);
	if (b->seen)
		return true;
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	release();
	return false;
}

void BLE_Stop(void)
{
	if (!s_b || gBtRaw.acl != on_acl)
		return;
	if (s_b->taken) {
		(void)ll_hci_disconnect(s_b->handle, 0x13);
		for (unsigned i = 0; i < 25u; i++) {
			BT_LeReport_t none;
			SYSTEM_WatchdogClear();
			SYSTEM_DelayMs(10);
			(void)BT_LePoll(&none);          // the stack runs in it
		}
	}
	gBtRaw.acl = 0;
	gBtRaw.evt = 0;
	BT_Raw(false);
	release();
}

uint8_t *BLE_Deep(bool deep)
{
	s_deep = deep;
	if (!s_b)
		return 0;
	queue_clear(s_b);
	return deep ? 0 : (uint8_t *)&s_b->slot[SHALLOW];
}

unsigned BLE_Room(void) { return s_b && s_b->listens && s_b->spares > 2u ? s_b->spares - 2u : 0; }
bool BLE_Idle(void) { return s_b && s_b->listens && !s_b->n && s_b->sent == s_b->done; }
void BLE_Fast(bool on) { s_fast = on; }
bool BLE_On(void) { return s_b != 0; }
bool BLE_Linked(void) { return s_b && s_b->up; }
bool BLE_Listening(void) { return s_b && s_b->listens; }
uint32_t BLE_Dropped(void) { return s_b ? s_b->dropped : 0; }

bool BLE_Joined(void)
{
	if (!s_b || !s_b->joined)
		return false;
	s_b->joined = false;
	return true;
}
