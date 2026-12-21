/* A copy: the original is shared/mavlink.h in the wyvern repository. */
/* MAVLink: frames in and out. The messages themselves are in messages.h. */
#ifndef WYVERN_MAVLINK_H
#define WYVERN_MAVLINK_H
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAV_FRAME_MAX 280

struct mav_frame {
	uint32_t id;
	uint8_t sys, comp;
	uint8_t checked;             /* 0: a message not in our list, checksum not verified */
	uint8_t pay[256];            /* zeros after the end, as MAVLink 2 asks */
	const uint8_t *raw;          /* the frame as received */
	int raw_len;
};

struct mav_in {
	uint8_t buf[2 * MAV_FRAME_MAX];
	int len;
	unsigned good, bad;          /* frames */
};

typedef void (*mav_cb)(void *ctx, const struct mav_frame *f);
void mav_feed(struct mav_in *m, const uint8_t *p, int n, mav_cb cb, void *ctx);

/* A payload, written field by field in wire order. */
struct mav_pay {
	uint8_t b[256];
	int n;
};
static inline void pay_u8(struct mav_pay *p, uint8_t v)   { p->b[p->n++] = v; }
static inline void pay_u16(struct mav_pay *p, uint16_t v) { pay_u8(p, v); pay_u8(p, v >> 8); }
static inline void pay_u32(struct mav_pay *p, uint32_t v) { pay_u16(p, v); pay_u16(p, v >> 16); }
static inline void pay_u64(struct mav_pay *p, uint64_t v) { pay_u32(p, v); pay_u32(p, v >> 32); }
static inline void pay_f(struct mav_pay *p, float v)
{
	uint32_t u;

	memcpy(&u, &v, 4);
	pay_u32(p, u);
}
/* a text field of n bytes, filled up with zeros */
static inline void pay_text(struct mav_pay *p, const char *s, int n)
{
	int i, l = (int)strnlen(s, n);

	for (i = 0; i < n; i++)
		pay_u8(p, i < l ? (uint8_t)s[i] : 0);
}

static inline uint16_t mav_u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static inline int16_t mav_i16(const uint8_t *p) { return (int16_t)mav_u16(p); }
static inline uint32_t mav_u32(const uint8_t *p)
{
	return (uint32_t)mav_u16(p) | (uint32_t)mav_u16(p + 2) << 16;
}
static inline int32_t mav_i32(const uint8_t *p) { return (int32_t)mav_u32(p); }
static inline float mav_f(const uint8_t *p)
{
	uint32_t u = mav_u32(p);
	float f;

	memcpy(&f, &u, 4);
	return f;
}

/* One MAVLink 2 frame into out (MAV_FRAME_MAX bytes); its length. */
int mav_frame(uint8_t *out, uint8_t seq, uint8_t sys, uint8_t comp, uint32_t id,
	      const struct mav_pay *p);

#ifdef __cplusplus
}
#endif
#endif
