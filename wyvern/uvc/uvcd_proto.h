/* A copy of the wyvern repository's gnd/uvcd/uvcd_proto.h: keep them the same. */
/* uvcd's socket (SOCK_SEQPACKET): the one shared header, also included by
 * kestrel-gnd (wyvern/uvc/uvc_out.cpp in the kestrel fork, a copy). Little
 * endian, same machine: plain structs.
 *
 *   uvcd -> kestrel  struct uvcd_want, on connect and at each change: what
 *                    the PC watches (on, size, rate) - nothing to make if off
 *   kestrel -> uvcd  struct uvcd_frame then the JPEG, one message per picture
 *                    of exactly the size wanted; cap_us: the picture's capture
 *                    time on CLOCK_MONOTONIC (0: unknown), for the latency
 */
#ifndef UVCD_PROTO_H
#define UVCD_PROTO_H
#include <stdint.h>

#define UVCD_SOCK_DEFAULT "/tmp/wyvern/uvcd.sock"
#define UVCD_WANT_MAGIC 0x31575655u     /* "UVW1" */
#define UVCD_FRAME_MAGIC 0x31465655u    /* "UVF1" */

struct uvcd_want {
	uint32_t magic;
	uint32_t on;
	uint32_t w, h;
	uint32_t interval;              /* 100 ns units */
};

struct uvcd_frame {
	uint32_t magic;
	uint32_t w, h;
	uint32_t len;                   /* the JPEG's bytes, which follow */
	uint64_t cap_us;
};

#endif
