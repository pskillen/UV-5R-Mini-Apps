/* KISS encoder and decoder.
 * Frames start and end with 0xC0. 0xC0 and 0xDB inside a frame are escaped.
 * Command 0x00 is data. The phone sends AX.25 without FCS, and the app adds the FCS before transmit.
 */
#include "kiss.h"

#include <stddef.h>

void *memcpy(void *to, const void *from, size_t n);

void kiss_init(Kiss *k)
{
	unsigned i;

	for (i = 0; i < sizeof *k; i++)
		((uint8_t *)k)[i] = 0;
	k->txdelay_ms = 300;                                   /* KISS 30 x 10 ms, as in aprs-pro */
	k->persist = 63;
	k->slot_ms = 100;                                      /* KISS 10 x 10 ms */
}

void kiss_parser_reset(Kiss *k)
{
	k->in = k->got = k->esc = k->over = k->bad = 0;
	k->n = 0;
}

uint16_t kiss_fcs(const uint8_t *p, unsigned n)
{
	uint16_t crc = 0xFFFFu;

	while (n--) {
		crc ^= *p++;
		for (int b = 0; b < 8; b++)
			crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0x8408u) : (uint16_t)(crc >> 1);
	}
	return (uint16_t)~crc;
}

static void finish(Kiss *k)
{
	uint16_t f;

	if (!k->got)
		return;
	if (k->cmd != KISS_DATA) {
		if (k->bad || k->esc)
			return;
		/* Return has no argument. A setting with no byte is left as it was. */
		switch (k->cmd) {
		case KISS_TXDELAY:  if (k->n >= 1u) k->txdelay_ms = (uint16_t)k->param * 10u; break;
		case KISS_P:        if (k->n >= 1u) k->persist = k->param; break;
		case KISS_SLOTTIME: if (k->n >= 1u) k->slot_ms = (uint16_t)k->param * 10u; break;
		case KISS_TXTAIL:   if (k->n >= 1u) k->txtail_ms = (uint16_t)k->param * 10u; break;
		case KISS_FULLDUP:  if (k->n >= 1u) k->fullduplex = k->param ? 1u : 0u; break;
		case KISS_SETHW:
			/* "AGE": the client understands AGE frames before cached data (see kiss.h) */
			if (k->n == 3u && k->hw[0] == 'A' && k->hw[1] == 'G' && k->hw[2] == 'E')
				k->age = 1;
			/* "TEL": the client wants battery and RSSI frames, and one now (see kiss.h) */
			else if (k->n == 3u && k->hw[0] == 'T' && k->hw[1] == 'E' && k->hw[2] == 'L') {
				k->tel = 1;
				k->tel_ask = 1;
			} else
				k->ignored++;
			break;
		default:            k->ignored++; break;
		}
		return;
	}
	if (k->bad || k->esc || k->over || k->n < KISS_PAYLOAD_MIN) {
		k->drops++;
		return;
	}
	f = kiss_fcs(k->buf, k->n);
	k->buf[k->n] = (uint8_t)f;
	k->buf[k->n + 1u] = (uint8_t)(f >> 8);
	if (kiss_queue(k, k->buf, k->n + 2u))
		k->accepted++;
}

/* Queue one air frame (payload + FCS). Returns 0 and counts a drop when the queue is full. */
int kiss_queue(Kiss *k, const uint8_t *frame, unsigned n)
{
	uint8_t slot;

	if (k->qn >= KISS_AIR_SLOTS || n > KISS_AIR_MAX) {
		k->drops++;
		return 0;
	}
	slot = (uint8_t)((k->qh + k->qn) % KISS_AIR_SLOTS);
	memcpy(k->q[slot], frame, n);
	k->qlen[slot] = (uint16_t)n;
	k->qn++;
	return 1;
}

static void byte_in(Kiss *k, uint8_t b)
{
	if (b == KISS_FEND) {
		if (k->in)
			finish(k);
		k->in = 1;
		k->got = k->esc = k->over = k->bad = 0;
		k->n = 0;
		return;
	}
	if (!k->in)
		return;
	if (!k->got) {
		k->cmd = (uint8_t)(b & 0x0Fu);
		k->got = 1;
		return;
	}
	if (b == KISS_FESC) {
		k->esc = 1;
		return;
	}
	if (k->esc) {
		if (b == KISS_TFEND)
			b = KISS_FEND;
		else if (b == KISS_TFESC)
			b = KISS_FESC;
		else
			k->bad = 1;
		k->esc = 0;
	}
	if (k->cmd == KISS_DATA) {
		if (k->n >= KISS_PAYLOAD_MAX)
			k->over = 1;
		else
			k->buf[k->n++] = b;
	} else {
		if (k->n < sizeof k->hw)
			k->hw[k->n] = b;
		if (k->n == 0u)
			k->param = b;
		if (k->n < 255u)
			k->n++;
	}
}

unsigned kiss_write(Kiss *k, const uint8_t *p, unsigned n)
{
	unsigned before = k->accepted;

	while (n--)
		byte_in(k, *p++);
	return k->accepted - before;
}

int kiss_pending(const Kiss *k)
{
	return k->qn;
}

unsigned kiss_take(Kiss *k, uint8_t *out, unsigned max)
{
	unsigned n;

	if (!k->qn)
		return 0;
	n = k->qlen[k->qh];
	if (n > max)
		return 0;
	memcpy(out, k->q[k->qh], n);
	k->qh = (uint8_t)((k->qh + 1u) % KISS_AIR_SLOTS);
	k->qn--;
	return n;
}

unsigned kiss_encode(const uint8_t *frame, unsigned n, uint8_t *out, unsigned max)
{
	unsigned k = 0, i;

	if (max < 3u)
		return 0;
	out[k++] = KISS_FEND;
	out[k++] = KISS_DATA;
	for (i = 0; i < n; i++) {
		uint8_t c = frame[i];
		unsigned need = (c == KISS_FEND || c == KISS_FESC) ? 2u : 1u;

		if (k + need + 1u > max)
			return 0;
		if (c == KISS_FEND) {
			out[k++] = KISS_FESC;
			out[k++] = KISS_TFEND;
		} else if (c == KISS_FESC) {
			out[k++] = KISS_FESC;
			out[k++] = KISS_TFESC;
		} else
			out[k++] = c;
	}
	out[k++] = KISS_FEND;
	return k;
}

unsigned kiss_preamble_flags(uint16_t txdelay_ms)
{
	unsigned pre = ((uint32_t)txdelay_ms * 3u + 19u) / 20u;

	if (pre < 8u)
		pre = 8u;
	if (pre > 150u)
		pre = 150u;
	return pre;
}

int kiss_csma(const Kiss *k, int carrier, uint32_t now, uint32_t start,
              uint32_t *next, int roll)
{
	uint16_t slot = k->slot_ms ? k->slot_ms : 10u;

	if (k->fullduplex)
		return 1;
	if (carrier) {
		/* Busy: the slot timer starts again when the channel goes idle (aprs-pro kiss_ready). */
		*next = now + slot;
		return 0;
	}
	if ((int32_t)(now - *next) < 0)
		return 0;                          /* idle, but this slot has not passed yet */
	*next = now + slot;
	/* KISS: P(transmit) = (p + 1) / 256, so p = 255 always sends and p = 0 sends on 1 roll in 256 */
	if ((unsigned)(roll & 255) <= k->persist)
		return 1;
	/* Safety net: a clear channel for 10 s sends anyway, so persistence 0 cannot hold a frame. */
	return (uint32_t)(now - start) >= 10000u;
}

unsigned kiss_encode_cmd(uint8_t cmd, const uint8_t *p, unsigned n, uint8_t *out, unsigned max)
{
	unsigned o = 0, i;

	if (max < 3u)
		return 0;
	out[o++] = KISS_FEND;
	out[o++] = (uint8_t)(cmd & 0x0Fu);
	for (i = 0; i < n; i++) {
		uint8_t b = p[i];

		if (b == KISS_FEND || b == KISS_FESC) {
			if (o + 3u > max)
				return 0;
			out[o++] = KISS_FESC;
			out[o++] = b == KISS_FEND ? KISS_TFEND : KISS_TFESC;
		} else {
			if (o + 2u > max)
				return 0;
			out[o++] = b;
		}
	}
	out[o++] = KISS_FEND;
	return o;
}

unsigned kiss_encode_age(uint32_t age_s, uint8_t *out, unsigned max)
{
	uint8_t p[KISS_AGE_LEN];

	if (age_s > 65535u)
		age_s = 65535u;
	p[0] = 'A';
	p[1] = 'G';
	p[2] = 'E';
	p[3] = (uint8_t)(age_s >> 8);
	p[4] = (uint8_t)age_s;
	return kiss_encode_cmd(KISS_SETHW, p, KISS_AGE_LEN, out, max);
}

unsigned kiss_encode_end(uint8_t *out, unsigned max)
{
	static const uint8_t p[3] = { 'E', 'N', 'D' };

	return kiss_encode_cmd(KISS_SETHW, p, 3u, out, max);
}

unsigned kiss_encode_tel(uint16_t mv, uint8_t pct, uint16_t rssi, uint16_t rssi_last, uint32_t last_s,
                         uint8_t *out, unsigned max)
{
	uint8_t p[KISS_TEL_LEN];

	if (last_s > 65535u)
		last_s = 65535u;
	p[0] = 'T';
	p[1] = 'E';
	p[2] = 'L';
	p[3] = (uint8_t)(mv >> 8);
	p[4] = (uint8_t)mv;
	p[5] = pct;
	p[6] = (uint8_t)(rssi >> 8);
	p[7] = (uint8_t)rssi;
	p[8] = (uint8_t)(rssi_last >> 8);
	p[9] = (uint8_t)rssi_last;
	p[10] = (uint8_t)(last_s >> 8);
	p[11] = (uint8_t)last_s;
	return kiss_encode_cmd(KISS_SETHW, p, KISS_TEL_LEN, out, max);
}
