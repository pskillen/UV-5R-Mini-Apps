// See sstv_link.h.
#include "sstv_link.h"

SstvLink_t *gSstvLink;

void SSTV_LinkInit(SstvLink_t *l, uint8_t format, uint8_t last_id)
{
	l->format = format;
	l->id = last_id;
	l->open = false;
	gSstvLink = l;
}

void SSTV_LinkStart(void)
{
	SstvLink_t *l = gSstvLink;
	uint8_t f[SSTV_WIRE_MAX];

	if (l->ky) {
		const SstvPic_t *p = l->pic;
		if (l->pics && p->begun && !p->done)
			SSTV_Out(SSTV_T_START, f, SSTV_Start(f, p->id, p->mode, SSTV_RGB_W, p->h, SSTV_F_RGB565));
	} else if (l->open)
		SSTV_Out(SSTV_T_START, f, SSTV_Start(f, l->id, l->mode, l->w, l->h, l->format));
}

static void send_row(uint8_t id, uint16_t row, uint8_t plane, const uint8_t *p, unsigned n, unsigned bytes)   // n bytes, `bytes` to a point
{
	uint8_t f[SSTV_WIRE_MAX];

	for (unsigned at = 0; at < n; at += SSTV_LINE_MAX) {
		unsigned k = n - at > SSTV_LINE_MAX ? SSTV_LINE_MAX : n - at;
		SSTV_Out(SSTV_T_LINE, f, SSTV_Line(f, id, row, plane, (uint16_t)(at / bytes), p + at, k));
	}
}

static uint8_t nearest(int32_t *v, int32_t to)           // the step from *v that comes nearest; *v is then what the phone has
{
	static const uint8_t STEP[8] = SSTV_STEPS;
	int32_t d = to - *v;
	uint8_t k = 0, down = d < 0 ? 8u : 0u;

	if (down)
		d = -d;
	while (k < 7u && 2 * d > STEP[k] + STEP[k + 1u])
		k++;
	*v += down ? -STEP[k] : STEP[k];
	*v = *v < 0 ? 0 : *v > 255 ? 255 : *v;
	return down | k;
}

static void send_packed(uint8_t id, uint16_t row, uint8_t plane, const uint8_t *p, unsigned n)   // n points, an even number
{
	uint8_t f[SSTV_WIRE_MAX], o[SSTV_LINE_MAX];

	for (unsigned at = 0; at < n; at += SSTV_PACK_MAX) {
		unsigned k = n - at > SSTV_PACK_MAX ? SSTV_PACK_MAX : n - at, b = 0;
		int32_t v = p[at];
		o[b++] = p[at];
		for (unsigned i = 0; i < k; i += 2u) {
			uint8_t low = nearest(&v, p[at + i]);
			o[b++] = (uint8_t)(low | nearest(&v, p[at + i + 1u]) << 4);
		}
		SSTV_Out(SSTV_T_LINE, f, SSTV_Line(f, id, row, plane, (uint16_t)at, o, b));
	}
}

static void clear_sums(SstvLink_t *l)
{
	for (unsigned i = 0; i < SSTV_RGB_W; i++)
		l->sy[i] = l->sr[i] = l->sb[i] = 0;
	l->n = 0;
}

static int32_t byte(int32_t v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static void pack(uint8_t *to, int32_t R, int32_t G, int32_t B)   // a point as RGB565
{
	uint32_t v;

	R = (R * 31 + 127) / 255;
	G = (G * 63 + 127) / 255;
	B = (B * 31 + 127) / 255;
	v = (uint32_t)(R << 11 | G << 5 | B);
	to[0] = (uint8_t)v;
	to[1] = (uint8_t)(v >> 8);
}

/* ---------------------------------------------------------------- the kept picture */
static void keep_row(SstvLink_t *l)      // the sums are a whole row
{
	SstvPic_t *old = l->pic, *p = &l->pic[l->pics - 1u];
	unsigned row = l->shown;
	uint8_t *y = l->ky + row * SSTV_RGB_W, *c = l->kc + row / 2u * SSTV_RGB_W;

	if (old != p && old->next <= (row | 1u))     // the phone has not got this row of the picture before, and will not
		old->next = (uint16_t)((row | 1u) + 1u);
	for (unsigned i = 0; i < SSTV_RGB_W; i++)
		y[i] = (uint8_t)((l->sy[i] + 2u) / 5u);
	for (unsigned i = 0; i < SSTV_RGB_W; i += 2u) {
		uint32_t r = (l->sr[i] + l->sr[i + 1u] + 5u) / 10u, b = (l->sb[i] + l->sb[i + 1u] + 5u) / 10u;
		c[i] = (uint8_t)(row & 1u ? (c[i] + r + 1u) / 2u : r);
		c[i + 1u] = (uint8_t)(row & 1u ? (c[i + 1u] + b + 1u) / 2u : b);
	}
	p->rows = (uint16_t)(row + 1u);
}

static void send_kept(const SstvLink_t *l, const SstvPic_t *p)
{
	const uint8_t *y = l->ky + p->next * SSTV_RGB_W, *c = l->kc + p->next / 2u * SSTV_RGB_W;
	uint8_t o[2u * SSTV_RGB_W];

	for (unsigned i = 0; i < SSTV_RGB_W; i++) {
		int32_t a = y[i] * 256, r = c[i & ~1u] - 128, b = c[i | 1u] - 128;
		pack(o + 2u * i, byte((a + 359 * r + 128) / 256), byte((a - 88 * b - 183 * r + 128) / 256), byte((a + 454 * b + 128) / 256));
	}
	send_row(p->id, p->next, 0, o, sizeof o, 2);
}

static void send_end(SstvPic_t *p)
{
	uint8_t f[SSTV_WIRE_MAX];

	SSTV_Out(SSTV_T_END, f, SSTV_End(f, p->id, p->rows, p->flags));
	p->done = true;
}

static void forget(SstvLink_t *l)        // the oldest
{
	l->pic[0] = l->pic[1];
	l->pics--;
}

void SSTV_LinkKeep(uint8_t *y, uint8_t *c)
{
	SstvLink_t *l = gSstvLink;

	for (; l->pics; forget(l))
		if (l->pic[0].begun && !l->pic[0].done)
			send_end(l->pic);
	l->ky = y && c ? y : 0;
	l->kc = c;
}

void SSTV_LinkAgain(void)
{
	SstvLink_t *l = gSstvLink;
	SstvPic_t *p = l->pic;

	if (!l->pics)
		return;
	p->begun = p->done = false;
	p->next = l->pics > 1u ? (uint16_t)((l->pic[1].rows + 1u) & ~1u) : 0;    // above that is the next picture already
}

bool SSTV_LinkSend(unsigned room, bool idle)
{
	SstvLink_t *l = gSstvLink;
	uint8_t f[SSTV_WIRE_MAX];

	while (l->ky && l->pics) {
		SstvPic_t *p = l->pic;
		if (p->done) {                   // only now: a phone that is lost before gets it again
			if (!idle)
				return true;
			forget(l);
		} else if (!p->begun) {
			if (!room)
				return true;
			SSTV_Out(SSTV_T_START, f, SSTV_Start(f, p->id, p->mode, SSTV_RGB_W, p->h, SSTV_F_RGB565));
			p->begun = true;
			room--;
			idle = false;
		} else if (p->next < p->rows) {
			if (room < SSTV_ROW_FRAMES)
				return true;
			send_kept(l, p);
			p->next++;
			room -= SSTV_ROW_FRAMES;
		} else if (p->ended) {
			if (!room)
				return true;
			send_end(p);
			room--;
			idle = false;
		} else
			return false;
	}
	return false;
}

/* ---------------------------------------------------------------- the rows */
static void add(SstvLink_t *l, const uint8_t *y, unsigned k)   // k fifths of a row; with the fifth it is sent
{
	for (unsigned i = 0; i < SSTV_RGB_W; i++) {
		l->sy[i] = (uint16_t)(l->sy[i] + k * y[i]);
		l->sr[i] = (uint16_t)(l->sr[i] + k * l->ry[i]);
		l->sb[i] = (uint16_t)(l->sb[i] + k * l->by[i]);
	}
	l->n = (uint8_t)(l->n + k);
	if (l->n < 5u || l->shown >= SSTV_RGB_H)
		return;
	for (unsigned i = 0; i < SSTV_RGB_W; i++) {
		int32_t a = l->sy[i] * 256, r = l->sr[i] - 640, b = l->sb[i] - 640;   // five times the value
		int32_t R = byte((a + 359 * r + 640) / 1280), G = byte((a - 88 * b - 183 * r + 640) / 1280), B = byte((a + 454 * b + 640) / 1280);
		pack(l->rgb + 2u * i, R, G, B);
	}
	SSTV_OutRow(l->shown, l->rgb);
	if (l->ky)
		keep_row(l);
	else if (l->format == SSTV_F_RGB565) {
		send_row(l->id, l->shown, 0, l->rgb, sizeof l->rgb, 2);
		l->rows++;
	}
	l->shown++;
	clear_sums(l);
}

static void rgb_row(SstvLink_t *l, const uint8_t *y)     // one row of the picture into the sums
{
	unsigned k = l->fifths, room = 5u - l->n;

	if (k > room) {
		add(l, y, room);
		k -= room;
	}
	add(l, y, k);
}

void SSTV_OnStart(const SstvMode_t *m, uint8_t flags)
{
	SstvLink_t *l = gSstvLink;

	(void)flags;
	l->id++;
	l->mode = m->mode;
	l->fifths = m->pairs > 124u ? 1 : 2;
	l->have = 0;
	l->w = l->format == SSTV_F_PACK ? SSTV_PD_W : SSTV_RGB_W;
	l->h = l->format == SSTV_F_PACK ? (uint16_t)(2u * m->pairs) : (uint16_t)(2u * m->pairs * l->fifths / 5u);
	l->rows = l->shown = 0;
	l->open = true;
	clear_sums(l);
	if (l->ky) {
		if (l->pics == 2u) {             // the phone is two behind
			if (l->pic[0].begun && !l->pic[0].done)
				send_end(l->pic);
			forget(l);
		}
		l->pic[l->pics++] = (SstvPic_t){ .id = l->id, .mode = l->mode, .h = l->h };
	} else
		SSTV_LinkStart();
}

static void narrow(uint8_t *to, const uint8_t *p)        // SSTV_PD_W points to SSTV_RGB_W: five to two
{
	for (unsigned i = 0; i < SSTV_RGB_W; i += 2u, p += 5) {
		to[i] = (uint8_t)((2u * p[0] + 2u * p[1] + p[2] + 2u) / 5u);
		to[i + 1u] = (uint8_t)((p[2] + 2u * p[3] + 2u * p[4] + 2u) / 5u);
	}
}

void SSTV_OnPlane(uint16_t pair, uint8_t plane, const uint8_t *p, uint16_t w)
{
	SstvLink_t *l = gSstvLink;
	uint8_t *to = plane == SSTV_P_Y1 ? l->y1 : plane == SSTV_P_RY ? l->ry : plane == SSTV_P_BY ? l->by : l->y2;

	if (l->format == SSTV_F_PACK) {
		if (plane == SSTV_P_RY || plane == SSTV_P_BY) {
			uint8_t c[SSTV_PD_W / 2u];
			for (unsigned i = 0; i < w / 2u; i++)
				c[i] = (uint8_t)((p[2u * i] + p[2u * i + 1u] + 1u) / 2u);
			send_packed(l->id, pair, plane, c, w / 2u);
		} else
			send_packed(l->id, pair, plane, p, w);
		narrow(to, p);
	} else
		for (unsigned i = 0; i < SSTV_RGB_W; i++)
			to[i] = p[i];
	l->have |= (uint8_t)(1u << plane);
	if (l->have != 15u)
		return;
	l->have = 0;
	if (l->format == SSTV_F_PACK)
		l->rows++;
	rgb_row(l, l->y1);
	rgb_row(l, l->y2);
}

void SSTV_OnEnd(uint16_t pairs, uint8_t flags)
{
	SstvLink_t *l = gSstvLink;
	uint8_t f[SSTV_WIRE_MAX];

	(void)pairs;
	l->open = false;
	if (l->ky && l->pics) {
		l->pic[l->pics - 1u].flags = flags;
		l->pic[l->pics - 1u].ended = true;
	} else
		SSTV_Out(SSTV_T_END, f, SSTV_End(f, l->id, l->rows, flags));
}
