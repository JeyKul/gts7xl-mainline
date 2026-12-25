// SPDX-License-Identifier: MIT
/*
 * gts7xl-gud: the Galaxy Tab S7+ as a USB monitor for a Linux PC.
 *
 * Device side of GUD (Generic USB Display, host driver drivers/gpu/drm/gud),
 * on FunctionFS: the PC gets a DRM connector, its compositor treats the tablet
 * as another monitor. Frames arrive as damaged rectangles (optionally LZ4) on a
 * bulk endpoint and go into a fullscreen Wayland surface; wp_viewporter scales
 * lower modes to the panel on the GPU.
 *
 *   gts7xl-gud /run/gts7xl-gud       (FunctionFS mount of function ffs.gud)
 *
 * gts7xl-gadgetd mounts the function for the desktop user and binds the
 * gadget once this program has written its descriptors.
 */
#define _GNU_SOURCE
#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <lz4.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>
#include <wayland-client.h>
#include "gud.h"
#include "xdg-shell-client-protocol.h"
#include "viewporter-client-protocol.h"

#define BULK_CHUNK	(1 << 20)	/* FunctionFS allocates the kernel buffer per read */
#define PANEL_W		2800
#define PANEL_H		1752

static const char *dir;
static int ep0 = -1, ep1 = -1;

/* --- modes ------------------------------------------------------------------ */

struct mode { uint16_t w, h; };
static const struct mode modes[] = {
	{ 2800, 1752 }, { 2240, 1400 }, { 1920, 1200 }, { 1680, 1050 },
	{ 1400, 876 }, { 1280, 800 },
};
#define NMODES (sizeof(modes) / sizeof(modes[0]))

static void mode_req(const struct mode *m, struct gud_display_mode_req *r, int preferred)
{
	memset(r, 0, sizeof(*r));
	r->clock = htole32((uint32_t)m->w * m->h * 60 / 1000);
	r->hdisplay = r->hsync_start = r->hsync_end = r->htotal = htole16(m->w);
	r->vdisplay = r->vsync_start = r->vsync_end = r->vtotal = htole16(m->h);
	r->flags = htole32(preferred ? GUD_DISPLAY_MODE_FLAG_PREFERRED : 0);
}

/* --- shared state (ep0 thread, bulk thread, Wayland loop) ------------------- */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t buf_cond = PTHREAD_COND_INITIALIZER;
static uint8_t last_status = GUD_STATUS_OK;

static struct gud_set_buffer_req pending_buf;
static int have_buf;

static int fb_w, fb_h, fb_fmt = GUD_PIXEL_FORMAT_XRGB8888;	/* committed */
static int new_w, new_h, new_fmt;				/* checked */
static uint32_t *fb;						/* XRGB8888, fb_w x fb_h */
static int dmg_x0, dmg_y0, dmg_x1, dmg_y1;			/* pending damage */
static int fb_gen;						/* bumps on a mode change */
static int shown;
static int wake_fd;

static void damage(int x, int y, int w, int h)
{
	if (dmg_x1 <= dmg_x0) {
		dmg_x0 = x; dmg_y0 = y; dmg_x1 = x + w; dmg_y1 = y + h;
		return;
	}
	if (x < dmg_x0) dmg_x0 = x;
	if (y < dmg_y0) dmg_y0 = y;
	if (x + w > dmg_x1) dmg_x1 = x + w;
	if (y + h > dmg_y1) dmg_y1 = y + h;
}

static void wake(void)
{
	uint64_t one = 1;

	if (write(wake_fd, &one, sizeof(one)) < 0)
		;
}

/* --- FunctionFS descriptors ------------------------------------------------- */

static int write_descriptors(void)
{
	struct {
		struct usb_functionfs_descs_head_v2 head;
		__le32 fs_count, hs_count, ss_count;
		struct { struct usb_interface_descriptor intf; struct usb_endpoint_descriptor_no_audio ep; }
			__attribute__((packed)) fs, hs;
		struct { struct usb_interface_descriptor intf; struct usb_endpoint_descriptor_no_audio ep;
			 struct usb_ss_ep_comp_descriptor comp; } __attribute__((packed)) ss;
	} __attribute__((packed)) d = { 0 };
	struct usb_interface_descriptor intf = {
		.bLength = sizeof(intf), .bDescriptorType = USB_DT_INTERFACE,
		.bNumEndpoints = 1, .bInterfaceClass = USB_CLASS_VENDOR_SPEC, .iInterface = 1,
	};
	struct usb_endpoint_descriptor_no_audio ep = {
		.bLength = sizeof(ep), .bDescriptorType = USB_DT_ENDPOINT,
		.bEndpointAddress = 1 | USB_DIR_OUT, .bmAttributes = USB_ENDPOINT_XFER_BULK,
	};
	struct {
		struct usb_functionfs_strings_head head;
		__le16 lang;
		char str[sizeof("GUD display")];
	} __attribute__((packed)) s = {
		.head = { htole32(FUNCTIONFS_STRINGS_MAGIC), htole32(sizeof(s)), htole32(1), htole32(1) },
		.lang = htole16(0x0409), .str = "GUD display",
	};

	d.head.magic = htole32(FUNCTIONFS_DESCRIPTORS_MAGIC_V2);
	d.head.length = htole32(sizeof(d));
	d.head.flags = htole32(FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC | FUNCTIONFS_HAS_SS_DESC);
	d.fs_count = d.hs_count = htole32(2);
	d.ss_count = htole32(3);
	d.fs.intf = d.hs.intf = d.ss.intf = intf;
	d.fs.ep = d.hs.ep = d.ss.ep = ep;
	d.fs.ep.wMaxPacketSize = htole16(64);
	d.hs.ep.wMaxPacketSize = htole16(512);
	d.ss.ep.wMaxPacketSize = htole16(1024);
	d.ss.comp = (struct usb_ss_ep_comp_descriptor){
		.bLength = sizeof(d.ss.comp), .bDescriptorType = USB_DT_SS_ENDPOINT_COMP, .bMaxBurst = 15,
	};

	if (write(ep0, &d, sizeof(d)) != sizeof(d) || write(ep0, &s, sizeof(s)) != sizeof(s)) {
		perror("gts7xl-gud: descriptors");
		return -1;
	}
	return 0;
}

/* --- control requests ------------------------------------------------------- */

static void reply(const void *buf, size_t len, uint16_t wlen)
{
	if (write(ep0, buf, len < wlen ? len : wlen) < 0)
		perror("gts7xl-gud: ep0 reply");
}

static void stall(int in)
{
	/* FunctionFS: the "wrong" direction halts ep0 */
	if (in) {
		if (read(ep0, NULL, 0) < 0)
			;
	} else {
		if (write(ep0, NULL, 0) < 0)
			;
	}
}

static int read_data(void *buf, size_t len, uint16_t wlen)
{
	uint8_t tmp[4096];
	ssize_t n;

	if (wlen > sizeof(tmp))
		return -1;
	n = read(ep0, tmp, wlen);
	if (n < 0)
		return -1;
	memset(buf, 0, len);
	memcpy(buf, tmp, (size_t)n < len ? (size_t)n : len);
	return n;
}

static int mode_index(const struct gud_display_mode_req *r)
{
	unsigned int i;

	for (i = 0; i < NMODES; i++)
		if (le16toh(r->hdisplay) == modes[i].w && le16toh(r->vdisplay) == modes[i].h)
			return i;
	return -1;
}

static void commit_state(void)
{
	pthread_mutex_lock(&lock);
	if (new_w && (new_w != fb_w || new_h != fb_h || !fb)) {
		free(fb);
		fb = calloc((size_t)new_w * new_h, 4);
		fb_w = new_w;
		fb_h = new_h;
		fb_gen++;
		damage(0, 0, fb_w, fb_h);
		fprintf(stderr, "gts7xl-gud: mode %dx%d format 0x%02x\n", fb_w, fb_h, new_fmt);
	}
	fb_fmt = new_fmt;
	pthread_mutex_unlock(&lock);
	wake();
}

static void setup(const struct usb_ctrlrequest *c)
{
	int in = c->bRequestType & USB_DIR_IN;
	uint16_t wlen = le16toh(c->wLength);
	uint8_t buf[512];

	if ((c->bRequestType & USB_TYPE_MASK) != USB_TYPE_VENDOR) {
		stall(in);
		return;
	}

	switch (c->bRequest) {
	case GUD_REQ_GET_STATUS:
		reply(&last_status, 1, wlen);
		return;
	case GUD_REQ_GET_DESCRIPTOR: {
		struct gud_display_descriptor_req d = {
			.magic = htole32(GUD_DISPLAY_MAGIC), .version = 1,
			.flags = htole32(GUD_DISPLAY_FLAG_STATUS_ON_SET),
			.compression = GUD_COMPRESSION_LZ4,
			.min_width = htole32(modes[NMODES - 1].w), .max_width = htole32(PANEL_W),
			.min_height = htole32(modes[NMODES - 1].h), .max_height = htole32(PANEL_H),
		};
		reply(&d, sizeof(d), wlen);
		return;
	}
	case GUD_REQ_GET_FORMATS: {
		static const uint8_t f[] = { GUD_PIXEL_FORMAT_XRGB8888, GUD_PIXEL_FORMAT_RGB565 };

		reply(f, sizeof(f), wlen);
		return;
	}
	case GUD_REQ_GET_PROPERTIES:
	case GUD_REQ_GET_CONNECTOR_PROPERTIES:
	case GUD_REQ_GET_CONNECTOR_EDID:
		reply(buf, 0, wlen);
		return;
	case GUD_REQ_GET_CONNECTORS: {
		struct gud_connector_descriptor_req cd = { .connector_type = GUD_CONNECTOR_TYPE_PANEL };

		reply(&cd, sizeof(cd), wlen);
		return;
	}
	case GUD_REQ_GET_CONNECTOR_STATUS:
		buf[0] = GUD_CONNECTOR_STATUS_CONNECTED;
		reply(buf, 1, wlen);
		return;
	case GUD_REQ_GET_CONNECTOR_MODES: {
		struct gud_display_mode_req m[NMODES];
		unsigned int i;

		for (i = 0; i < NMODES; i++)
			mode_req(&modes[i], &m[i], i == 0);
		reply(m, sizeof(m), wlen);
		return;
	}
	case GUD_REQ_SET_CONNECTOR_FORCE_DETECT:
	case GUD_REQ_SET_CONTROLLER_ENABLE:
	case GUD_REQ_SET_DISPLAY_ENABLE:
		if (read_data(buf, sizeof(buf), wlen) < 0)
			return;
		if (c->bRequest == GUD_REQ_SET_DISPLAY_ENABLE) {
			pthread_mutex_lock(&lock);
			shown = wlen ? buf[0] : 0;
			pthread_mutex_unlock(&lock);
			wake();
		}
		last_status = GUD_STATUS_OK;
		return;
	case GUD_REQ_SET_BUFFER: {
		struct gud_set_buffer_req r;

		if (read_data(&r, sizeof(r), wlen) < 0)
			return;
		pthread_mutex_lock(&lock);
		if (le32toh(r.x) + le32toh(r.width) > (uint32_t)fb_w ||
		    le32toh(r.y) + le32toh(r.height) > (uint32_t)fb_h) {
			last_status = GUD_STATUS_INVALID_PARAMETER;
		} else {
			pending_buf = r;
			have_buf = 1;
			last_status = GUD_STATUS_OK;
			pthread_cond_signal(&buf_cond);
		}
		pthread_mutex_unlock(&lock);
		return;
	}
	case GUD_REQ_SET_STATE_CHECK: {
		struct gud_state_req s;
		int mi;

		if (read_data(&s, sizeof(s), wlen) < 0)
			return;
		mi = mode_index(&s.mode);
		if (mi < 0 || (s.format != GUD_PIXEL_FORMAT_XRGB8888 && s.format != GUD_PIXEL_FORMAT_RGB565)) {
			last_status = GUD_STATUS_INVALID_PARAMETER;
			return;
		}
		new_w = modes[mi].w;
		new_h = modes[mi].h;
		new_fmt = s.format;
		last_status = GUD_STATUS_OK;
		return;
	}
	case GUD_REQ_SET_STATE_COMMIT:
		if (read_data(buf, sizeof(buf), wlen) < 0)
			return;
		commit_state();
		last_status = GUD_STATUS_OK;
		return;
	default:
		last_status = GUD_STATUS_REQUEST_NOT_SUPPORTED;
		stall(in);
	}
}

/* --- bulk pixels ------------------------------------------------------------ */

static int read_full(int fd, uint8_t *p, size_t len)
{
	while (len) {
		ssize_t n = read(fd, p, len > BULK_CHUNK ? BULK_CHUNK : len);

		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

static void *bulk_thread(void *arg)
{
	uint8_t *raw = NULL, *pix = NULL;
	size_t raw_cap = 0, pix_cap = 0;
	char path[256];

	snprintf(path, sizeof(path), "%s/ep1", dir);
	for (;;) {
		struct gud_set_buffer_req r;
		uint32_t x, y, w, h, len, clen, bpp, row, i, j;
		uint8_t *src;

		if (ep1 < 0) {
			ep1 = open(path, O_RDONLY);
			if (ep1 < 0) {
				usleep(200000);
				continue;
			}
		}

		pthread_mutex_lock(&lock);
		while (!have_buf)
			pthread_cond_wait(&buf_cond, &lock);
		r = pending_buf;
		have_buf = 0;
		bpp = fb_fmt == GUD_PIXEL_FORMAT_RGB565 ? 2 : 4;
		pthread_mutex_unlock(&lock);

		x = le32toh(r.x); y = le32toh(r.y); w = le32toh(r.width); h = le32toh(r.height);
		len = le32toh(r.length);
		clen = r.compression ? le32toh(r.compressed_length) : len;
		if (getenv("GUD_DEBUG"))
			fprintf(stderr, "gts7xl-gud: buffer %ux%u+%u+%u len %u comp %u clen %u\n",
				w, h, x, y, len, r.compression, clen);
		if (raw_cap < clen) { free(raw); raw_cap = clen; raw = malloc(raw_cap); }
		if (pix_cap < len) { free(pix); pix_cap = len; pix = malloc(pix_cap); }
		if (!raw || !pix || read_full(ep1, raw, clen) < 0) {
			perror("gts7xl-gud: bulk read");
			close(ep1);
			ep1 = -1;
			continue;
		}
		src = raw;
		if (r.compression & GUD_COMPRESSION_LZ4) {
			if (LZ4_decompress_safe((char *)raw, (char *)pix, clen, len) != (int)len) {
				fprintf(stderr, "gts7xl-gud: LZ4 failed\n");
				continue;
			}
			src = pix;
		}

		pthread_mutex_lock(&lock);
		if (fb && x + w <= (uint32_t)fb_w && y + h <= (uint32_t)fb_h && len >= w * h * bpp) {
			row = w * bpp;
			for (j = 0; j < h; j++) {
				uint32_t *d = fb + (size_t)(y + j) * fb_w + x;
				uint8_t *s = src + (size_t)j * row;

				if (bpp == 4) {
					memcpy(d, s, row);
				} else {
					for (i = 0; i < w; i++) {
						uint16_t p = s[2 * i] | s[2 * i + 1] << 8;
						uint32_t rr = (p >> 11) & 0x1f, gg = (p >> 5) & 0x3f, bb = p & 0x1f;

						d[i] = (rr << 19 | (rr >> 2) << 16) | (gg << 10 | (gg >> 4) << 8) |
						       (bb << 3 | bb >> 2);
					}
				}
			}
			damage(x, y, w, h);
		}
		pthread_mutex_unlock(&lock);
		wake();
	}
	return NULL;
}

static void *ep0_thread(void *arg)
{
	struct usb_functionfs_event ev[4];

	for (;;) {
		ssize_t n = read(ep0, ev, sizeof(ev));
		int i;

		if (n < 0) {
			if (errno == EBADF || errno == ENODEV) {
				perror("gts7xl-gud: ep0");
				exit(1);
			}
			/* EINTR, ESHUTDOWN, EL2HLT after a stall: keep serving */
			usleep(10000);
			continue;
		}
		for (i = 0; i < n / (ssize_t)sizeof(ev[0]); i++) {
			switch (ev[i].type) {
			case FUNCTIONFS_SETUP:
				setup(&ev[i].u.setup);
				break;
			case FUNCTIONFS_ENABLE:
				fprintf(stderr, "gts7xl-gud: connected\n");
				break;
			case FUNCTIONFS_DISABLE:
			case FUNCTIONFS_UNBIND:
				pthread_mutex_lock(&lock);
				shown = 0;
				pthread_mutex_unlock(&lock);
				wake();
				break;
			}
		}
	}
	return NULL;
}

/* --- Wayland ---------------------------------------------------------------- */

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wp_viewporter *vporter;
static struct wl_seat *seat;
static struct wl_touch *touch;
static int fingers;
static double four_since;	/* when the 4th finger came down, 0 if not */
static int hinted;
static struct wl_surface *surf;
static struct xdg_surface *xsurf;
static struct xdg_toplevel *top;
static struct wp_viewport *vp;
static int surf_w, surf_h, configured, mapped;

struct buffer {
	struct wl_buffer *wb;
	uint32_t *px;
	int w, h, busy, gen;
	int dx0, dy0, dx1, dy1;	/* region still to copy into this buffer */
};
static struct buffer bufs[2];
static int frame_pending;

static void buf_release(void *data, struct wl_buffer *wb)
{
	((struct buffer *)data)->busy = 0;
}
static const struct wl_buffer_listener buf_listener = { buf_release };

static int buf_make(struct buffer *b, int w, int h)
{
	int stride = w * 4, size = stride * h, fd;
	struct wl_shm_pool *pool;

	if (b->wb) {
		wl_buffer_destroy(b->wb);
		munmap(b->px, (size_t)b->w * b->h * 4);
	}
	fd = memfd_create("gud", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0)
		return -1;
	b->px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	pool = wl_shm_create_pool(shm, fd, size);
	b->wb = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
	wl_buffer_add_listener(b->wb, &buf_listener, b);
	wl_shm_pool_destroy(pool);
	close(fd);
	b->w = w; b->h = h; b->busy = 0;
	b->dx0 = 0; b->dy0 = 0; b->dx1 = w; b->dy1 = h;
	return 0;
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t t);
static const struct wl_callback_listener frame_listener = { frame_done };

static void present(void)
{
	struct buffer *b = NULL;
	int i, x0, y0, x1, y1;

	if (!configured || frame_pending)
		return;

	pthread_mutex_lock(&lock);
	if (!shown || !fb) {
		pthread_mutex_unlock(&lock);
		if (mapped) {
			/* Unmap; a new initial commit asks for the configure a remap needs */
			wl_surface_attach(surf, NULL, 0, 0);
			wl_surface_commit(surf);
			mapped = 0;
			configured = 0;
			xdg_toplevel_set_fullscreen(top, NULL);
			wl_surface_commit(surf);
		}
		return;
	}
	/* New damage applies to both buffers */
	if (dmg_x1 > dmg_x0) {
		for (i = 0; i < 2; i++) {
			struct buffer *c = &bufs[i];

			if (c->dx1 <= c->dx0) {
				c->dx0 = dmg_x0; c->dy0 = dmg_y0; c->dx1 = dmg_x1; c->dy1 = dmg_y1;
			} else {
				if (dmg_x0 < c->dx0) c->dx0 = dmg_x0;
				if (dmg_y0 < c->dy0) c->dy0 = dmg_y0;
				if (dmg_x1 > c->dx1) c->dx1 = dmg_x1;
				if (dmg_y1 > c->dy1) c->dy1 = dmg_y1;
			}
		}
		x0 = dmg_x0; y0 = dmg_y0; x1 = dmg_x1; y1 = dmg_y1;
		dmg_x1 = dmg_x0 = 0;
	} else if (mapped) {
		pthread_mutex_unlock(&lock);
		return;
	} else {
		x0 = 0; y0 = 0; x1 = fb_w; y1 = fb_h;
	}
	for (i = 0; i < 2; i++)
		if (!bufs[i].busy) {
			b = &bufs[i];
			break;
		}
	if (!b) {
		pthread_mutex_unlock(&lock);
		return;
	}
	if (b->w != fb_w || b->h != fb_h || b->gen != fb_gen) {
		buf_make(b, fb_w, fb_h);
		b->gen = fb_gen;
	}
	for (i = b->dy0; i < b->dy1; i++)
		memcpy(b->px + (size_t)i * fb_w + b->dx0, fb + (size_t)i * fb_w + b->dx0,
		       (size_t)(b->dx1 - b->dx0) * 4);
	b->dx0 = b->dx1 = 0;
	pthread_mutex_unlock(&lock);

	wp_viewport_set_destination(vp, surf_w > 0 ? surf_w : fb_w / 2, surf_h > 0 ? surf_h : fb_h / 2);
	wl_surface_attach(surf, b->wb, 0, 0);
	wl_surface_damage_buffer(surf, x0, y0, x1 - x0, y1 - y0);
	wl_callback_add_listener(wl_surface_frame(surf), &frame_listener, NULL);
	frame_pending = 1;
	b->busy = 1;
	wl_surface_commit(surf);
	mapped = 1;
	if (!hinted) {
		hinted = 1;
		if (system("notify-send -a 'USB Gadgets' -i video-display 'Second display' "
			   "'To leave: hover the pen in the top-right corner, or hold four fingers on the screen.' &"))
			;
	}
}

static void frame_done(void *data, struct wl_callback *cb, uint32_t t)
{
	wl_callback_destroy(cb);
	frame_pending = 0;
	present();
}

static void xs_configure(void *data, struct xdg_surface *s, uint32_t serial)
{
	xdg_surface_ack_configure(s, serial);
	configured = 1;
	present();
}
static const struct xdg_surface_listener xs_listener = { xs_configure };

static void top_configure(void *data, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st)
{
	if (w > 0 && h > 0) {
		surf_w = w;
		surf_h = h;
	}
}
static void top_close(void *data, struct xdg_toplevel *t)
{
	exit(0);
}
static void top_bounds(void *data, struct xdg_toplevel *t, int32_t w, int32_t h) { }
static void top_caps(void *data, struct xdg_toplevel *t, struct wl_array *c) { }
static const struct xdg_toplevel_listener top_listener = { top_configure, top_close, top_bounds, top_caps };

/* Four fingers held for a moment: hand the tablet back (gts7xl-gadgetd) */
static double now_s(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void t_down(void *d, struct wl_touch *t, uint32_t serial, uint32_t time, struct wl_surface *s,
		   int32_t id, wl_fixed_t x, wl_fixed_t y)
{
	if (++fingers == 4)
		four_since = now_s();
}
static void t_up(void *d, struct wl_touch *t, uint32_t serial, uint32_t time, int32_t id)
{
	if (fingers > 0 && --fingers < 4)
		four_since = 0;
}
static void t_motion(void *d, struct wl_touch *t, uint32_t time, int32_t id, wl_fixed_t x, wl_fixed_t y) { }
static void t_frame(void *d, struct wl_touch *t) { }
static void t_cancel(void *d, struct wl_touch *t)
{
	fingers = 0;
	four_since = 0;
}
static void t_shape(void *d, struct wl_touch *t, int32_t id, wl_fixed_t ma, wl_fixed_t mi) { }
static void t_orient(void *d, struct wl_touch *t, int32_t id, wl_fixed_t o) { }
static const struct wl_touch_listener touch_listener = {
	t_down, t_up, t_motion, t_frame, t_cancel, t_shape, t_orient,
};

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps)
{
	if ((caps & WL_SEAT_CAPABILITY_TOUCH) && !touch) {
		touch = wl_seat_get_touch(s);
		wl_touch_add_listener(touch, &touch_listener, NULL);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *n) { }
static const struct wl_seat_listener seat_listener = { seat_caps, seat_name };

static void check_fingers(void)
{
	if (four_since && now_s() - four_since > 0.8) {
		four_since = 0;
		fprintf(stderr, "gts7xl-gud: four fingers, giving the tablet back\n");
		if (system("busctl --system call org.gts7xl.Gadget /org/gts7xl/Gadget "
			   "org.gts7xl.Gadget GiveBack >/dev/null 2>&1 &"))
			;
	}
}

static void wm_ping(void *data, struct xdg_wm_base *w, uint32_t serial)
{
	xdg_wm_base_pong(w, serial);
}
static const struct xdg_wm_base_listener wm_listener = { wm_ping };

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	if (!strcmp(iface, wl_compositor_interface.name))
		comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, xdg_wm_base_interface.name)) {
		wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(wm, &wm_listener, NULL);
	} else if (!strcmp(iface, wp_viewporter_interface.name)) {
		vporter = wl_registry_bind(r, name, &wp_viewporter_interface, 1);
	} else if (!strcmp(iface, wl_seat_interface.name) && !seat) {
		seat = wl_registry_bind(r, name, &wl_seat_interface, 5);
		wl_seat_add_listener(seat, &seat_listener, NULL);
	}
}
static void reg_remove(void *data, struct wl_registry *r, uint32_t name) { }
static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(int argc, char **argv)
{
	pthread_t t0, t1;
	char path[256];

	dir = argc > 1 ? argv[1] : "/run/gts7xl-gud";
	snprintf(path, sizeof(path), "%s/ep0", dir);
	ep0 = open(path, O_RDWR);
	if (ep0 < 0) {
		perror(path);
		return 1;
	}
	if (write_descriptors())
		return 1;

	dpy = wl_display_connect(NULL);
	if (!dpy) {
		fprintf(stderr, "gts7xl-gud: no Wayland display\n");
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(dpy), &reg_listener, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !shm || !wm || !vporter) {
		fprintf(stderr, "gts7xl-gud: compositor lacks xdg-shell or viewporter\n");
		return 1;
	}
	surf = wl_compositor_create_surface(comp);
	vp = wp_viewporter_get_viewport(vporter, surf);
	xsurf = xdg_wm_base_get_xdg_surface(wm, surf);
	xdg_surface_add_listener(xsurf, &xs_listener, NULL);
	top = xdg_surface_get_toplevel(xsurf);
	xdg_toplevel_add_listener(top, &top_listener, NULL);
	xdg_toplevel_set_title(top, "Second display");
	xdg_toplevel_set_app_id(top, "org.gts7xl.Gud");
	xdg_toplevel_set_fullscreen(top, NULL);
	wl_surface_commit(surf);

	wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	pthread_create(&t0, NULL, ep0_thread, NULL);
	pthread_create(&t1, NULL, bulk_thread, NULL);
	fprintf(stderr, "gts7xl-gud: ready on %s\n", dir);

	for (;;) {
		struct pollfd p[2] = { { wl_display_get_fd(dpy), POLLIN, 0 }, { wake_fd, POLLIN, 0 } };
		uint64_t v;

		while (wl_display_prepare_read(dpy) != 0)
			wl_display_dispatch_pending(dpy);
		wl_display_flush(dpy);
		if (poll(p, 2, four_since ? 100 : -1) < 0 && errno != EINTR) {
			wl_display_cancel_read(dpy);
			return 1;
		}
		if (p[0].revents & POLLIN) {
			if (wl_display_read_events(dpy) < 0)
				return 1;
		} else {
			wl_display_cancel_read(dpy);
		}
		wl_display_dispatch_pending(dpy);
		check_fingers();
		if (p[1].revents & POLLIN) {
			if (read(wake_fd, &v, sizeof(v)) < 0)
				;
			present();
		}
	}
}
