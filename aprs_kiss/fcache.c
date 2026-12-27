/* Store-and-forward cache for heard AX.25 frames. See fcache.h. */
#include "fcache.h"

static uint8_t at(const FCache *c, unsigned off)
{
	return c->buf[off % FCACHE_BYTES];
}

static void put_at(FCache *c, unsigned off, uint8_t b)
{
	c->buf[off % FCACHE_BYTES] = b;
}

static unsigned rec_len(const FCache *c, unsigned off)
{
	return (unsigned)at(c, off) | (unsigned)at(c, off + 1u) << 8;
}

static uint32_t rec_time(const FCache *c, unsigned off)
{
	return (uint32_t)at(c, off + 2u) | (uint32_t)at(c, off + 3u) << 8 |
	       (uint32_t)at(c, off + 4u) << 16 | (uint32_t)at(c, off + 5u) << 24;
}

void fcache_init(FCache *c)
{
	c->head = c->used = c->count = c->dropped = c->dupes = 0;
}

/* 1 if the record at off holds exactly this frame */
static int same(const FCache *c, unsigned off, const uint8_t *frame, unsigned n)
{
	unsigned i;

	if (rec_len(c, off) != n)
		return 0;
	for (i = 0; i < n; i++)
		if (at(c, off + FCACHE_HDR + i) != frame[i])
			return 0;
	return 1;
}

int fcache_put(FCache *c, const uint8_t *frame, unsigned n, uint32_t now_ms)
{
	unsigned need = FCACHE_HDR + n, off, i;

	if (!n || n > FCACHE_FRAME_MAX || need > FCACHE_BYTES)
		return 0;
	/* exact duplicate heard within the window: keep the first one */
	off = c->head;
	for (i = 0; i < c->count; i++) {
		unsigned len = rec_len(c, off);

		if (same(c, off, frame, n) && (uint32_t)(now_ms - rec_time(c, off)) < FCACHE_DUPE_MS) {
			c->dupes++;
			return 0;
		}
		off += FCACHE_HDR + len;
	}
	while (c->used + need > FCACHE_BYTES && c->count) {
		fcache_pop(c);
		c->dropped++;
	}
	off = (unsigned)c->head + c->used;
	put_at(c, off, (uint8_t)n);
	put_at(c, off + 1u, (uint8_t)(n >> 8));
	put_at(c, off + 2u, (uint8_t)now_ms);
	put_at(c, off + 3u, (uint8_t)(now_ms >> 8));
	put_at(c, off + 4u, (uint8_t)(now_ms >> 16));
	put_at(c, off + 5u, (uint8_t)(now_ms >> 24));
	for (i = 0; i < n; i++)
		put_at(c, off + FCACHE_HDR + i, frame[i]);
	c->used = (uint16_t)(c->used + need);
	c->count++;
	return 1;
}

unsigned fcache_peek(FCache *c, uint8_t *out, unsigned max, uint32_t *t_ms)
{
	unsigned n, i;

	if (!c->count)
		return 0;
	n = rec_len(c, c->head);
	if (n > max) {
		fcache_pop(c);
		c->dropped++;
		return 0;
	}
	if (t_ms)
		*t_ms = rec_time(c, c->head);
	for (i = 0; i < n; i++)
		out[i] = at(c, c->head + FCACHE_HDR + i);
	return n;
}

void fcache_pop(FCache *c)
{
	unsigned len;

	if (!c->count)
		return;
	len = FCACHE_HDR + rec_len(c, c->head);
	c->head = (uint16_t)((c->head + len) % FCACHE_BYTES);
	c->used = (uint16_t)(c->used - len);
	c->count--;
	if (!c->count)
		c->head = c->used = 0;
}
