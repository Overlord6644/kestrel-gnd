/* A copy: the original is shared/mavlink.c in the wyvern repository. */
#include "mavlink.h"
#include "messages.h"

static const struct { uint32_t id; uint8_t crc; } known[] = {
#define X(name, id, crc) { id, crc },
	MAV_MESSAGES(X)
#undef X
};

static int crc_seed(uint32_t id)
{
	unsigned i;

	for (i = 0; i < sizeof(known) / sizeof(known[0]); i++)
		if (known[i].id == id)
			return known[i].crc;
	return -1;
}

static uint16_t crc_add(uint16_t crc, uint8_t b)
{
	b ^= crc & 0xff;
	b ^= b << 4;
	return (crc >> 8) ^ (uint16_t)(b << 8) ^ (uint16_t)(b << 3) ^ (b >> 4);
}

static uint16_t crc_of(const uint8_t *p, int n, uint8_t seed)
{
	uint16_t crc = 0xffff;

	while (n--)
		crc = crc_add(crc, *p++);
	return crc_add(crc, seed);
}

int mav_frame(uint8_t *out, uint8_t seq, uint8_t sys, uint8_t comp, uint32_t id,
	      const struct mav_pay *p)
{
	int n = p->n;
	uint16_t crc;

	while (n > 1 && !p->b[n - 1])
		n--;
	out[0] = 0xfd;
	out[1] = n;
	out[2] = out[3] = 0;
	out[4] = seq;
	out[5] = sys;
	out[6] = comp;
	out[7] = id;
	out[8] = id >> 8;
	out[9] = id >> 16;
	memcpy(out + 10, p->b, n);
	crc = crc_of(out + 1, 9 + n, crc_seed(id));
	out[10 + n] = crc;
	out[11 + n] = crc >> 8;
	return 12 + n;
}

/* The frame at p. >0: its length; 0: more bytes needed; -1: not a frame. */
static int take(const uint8_t *p, int n, struct mav_frame *f)
{
	int v2 = p[0] == 0xfd, head = v2 ? 10 : 6, body, total, seed;

	if (p[0] != 0xfd && p[0] != 0xfe)
		return -1;
	if (n < 3)
		return 0;
	if (v2 && p[2] & ~1)         /* flags no reader may ignore */
		return -1;
	body = head + p[1] + 2;
	total = body + (v2 && p[2] & 1 ? 13 : 0);
	if (n < total)
		return 0;
	f->id = v2 ? p[7] | (uint32_t)p[8] << 8 | (uint32_t)p[9] << 16 : p[5];
	f->sys = v2 ? p[5] : p[3];
	f->comp = v2 ? p[6] : p[4];
	seed = crc_seed(f->id);
	f->checked = seed >= 0;
	if (seed >= 0 && crc_of(p + 1, body - 3, seed) != mav_u16(p + body - 2))
		return -1;
	/* not in our list, so its checksum says nothing: it is a frame when another one
	 * starts right behind it */
	if (seed < 0 && n == total)
		return 0;
	if (seed < 0 && p[total] != 0xfd && p[total] != 0xfe)
		return -1;
	memset(f->pay, 0, sizeof(f->pay));
	memcpy(f->pay, p + head, p[1]);
	f->raw = p;
	f->raw_len = total;
	return total;
}

void mav_feed(struct mav_in *m, const uint8_t *p, int n, mav_cb cb, void *ctx)
{
	struct mav_frame f;

	while (n > 0 || m->len > 0) {
		int at = 0, room = (int)sizeof(m->buf) - m->len, k = n < room ? n : room, r;

		memcpy(m->buf + m->len, p, k);
		m->len += k;
		p += k;
		n -= k;
		while (at < m->len && (r = take(m->buf + at, m->len - at, &f))) {
			if (r < 0) {
				if (m->buf[at] == 0xfd || m->buf[at] == 0xfe)
					m->bad++;
				at++;
				continue;
			}
			m->good++;
			cb(ctx, &f);
			at += r;
		}
		m->len -= at;
		memmove(m->buf, m->buf + at, m->len);
		if (!n)
			return;      /* what is left waits for more bytes */
	}
}
