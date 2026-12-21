/*
 * drm.h offers a list of methods to use linux DRM and perform modeset to display video frames and the OSD. 
 * It uses two different planes for the OSD and the video feed.
 * The OSD is drawn using lib cairo.
 */

#ifndef DRM_H
#define DRM_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include "display/kms/mode_follow.h"
#include <drm_fourcc.h>
#include <pthread.h>
#include <assert.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OSD_BUF_COUNT	1	/* restore_planes_zpos's, made at exit */

struct drm_object {
	drmModeObjectProperties *props;
	drmModePropertyRes **props_info;
	uint32_t id;
};

struct modeset_buf {
	uint32_t width;
	uint32_t height;
	uint32_t stride;
	uint32_t size;
	uint32_t handle;
	uint8_t *map;
	int fb;
};

struct modeset_output {
	struct drm_object connector;
	struct drm_object crtc;
	drmModeCrtc *saved_crtc;

	drmModeModeInfo mode;
	int mode_unlisted;   /* a standard timing the screen does not list (std_modes.h), picked by the user */
	uint32_t mode_blob_id;
	uint32_t crtc_index;
	int video_crtc_width;
	int video_crtc_height;

	// OSD variables
	drmModeAtomicReq *osd_request;
	unsigned int osd_buf_switch;
	struct modeset_buf osd_bufs[OSD_BUF_COUNT];
	struct drm_object osd_plane;


	// Video variables
	drmModeAtomicReq *video_request;
	struct drm_object video_plane;
	/* A second plane that takes the picture's format, or id 0: the picture's
	 * lower part, when its top half goes up before the rest (DrmDevice::page_flip). */
	struct drm_object video2_plane;
	uint32_t video_format;
	uint32_t video_frm_width;
	uint32_t video_frm_height;
	int video_fb_x, video_fb_y, video_fb_width, video_fb_height;
	int video_fb_id;

    // Used to calculate latency
    uint64_t decoding_pts;
	int video_poc;

	bool cleanup;
	bool initialized;
	bool allow_vrr;
	bool vrr_capable;	/* the connector's vrr_capable: a FreeSync/VRR sink */

	/* Called around modeset_perform_modeset's commit: before it (ok -1), to
	 * add to the request (the screen's writeback, display/writeback.hpp), and
	 * after it (ok 1 or 0). NULL: none. */
	void (*commit_hook)(drmModeAtomicReq *req, int ok, void *ctx);
	void *commit_hook_ctx;
};


typedef struct {
	struct drm_object *plane;
	int fb_id;
	uint32_t width;
	uint32_t height;
	int zpos;
} plane_info;

int modeset_open(int *out, const char *node);

int64_t get_property_value(int fd, drmModeObjectPropertiesPtr props,const char *name);

void modeset_get_object_properties(int fd, struct drm_object *obj, uint32_t type);

int set_drm_object_property(drmModeAtomicReq *req, struct drm_object *obj,  const char *name, uint64_t value);

int modeset_find_crtc(int fd, drmModeRes *res, drmModeConnector *conn, struct modeset_output *out);

const char* drm_fourcc_to_string(uint32_t fourcc);

int modeset_find_plane(int fd, struct modeset_output *out, struct drm_object *plane_out, uint32_t plane_format, int exclude_plane_id);
/* The same, passing over planes that also take avoid_format (0: none). */
int modeset_find_plane_avoiding(int fd, struct modeset_output *out, struct drm_object *plane_out,
                                uint32_t plane_format, int exclude_plane_id, uint32_t avoid_format);

void modeset_drm_object_fini(struct drm_object *obj);

int modeset_setup_objects(int fd, struct modeset_output *out);

void modeset_destroy_objects(int fd, struct modeset_output *out);

int modeset_create_fb(int fd, struct modeset_buf *buf);

void modeset_destroy_fb(int fd, struct modeset_buf *buf);

int modeset_setup_framebuffers(int fd, drmModeConnector *conn, struct modeset_output *out);

void modeset_output_destroy(int fd, struct modeset_output *out);

/* With no mode asked for (Auto), the mode is modeset_pick_auto()'s
 * (mode_follow.h); one the kernel refuses in a test commit gives way to the
 * next in Auto's order. */
struct kms_mode_key;
/* mode: Screen Mode's (display/mode_key.h) - listed, its standard timing
 * ("!") or FAST ("F"); NULL or w 0 for Auto. */
struct modeset_output *modeset_output_create(int fd, drmModeRes *res, drmModeConnector *conn, const struct kms_mode_key *mode);

int modeset_prepare(int fd, struct modeset_output *output_list, const struct kms_mode_key *mode);


int modeset_perform_modeset(int fd, struct modeset_output *out, drmModeAtomicReq * req, plane_info* video_info, plane_info* osd_info);

int modeset_atomic_prepare_commit(int fd, struct modeset_output *out, drmModeAtomicReq *req, struct drm_object *plane, int fb_id, uint32_t width, uint32_t height, int zpos, bool full_modeset);

void restore_planes_zpos(int fd, struct modeset_output *output_list);

void modeset_cleanup(int fd, struct modeset_output *output_list);

static void modeset_paint_framebuffer(struct modeset_output *out);

#ifdef __cplusplus
}
#endif

#endif
