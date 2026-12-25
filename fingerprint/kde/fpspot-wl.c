// SPDX-License-Identifier: MIT
/*
 * gts7xl-fpspot-wl: lights the Galaxy Tab S7+'s under-display fingerprint sensor
 * on KDE Plasma (any wlr-layer-shell compositor), also over the lock screen.
 *
 * While gts7xl-fpbridge runs an enroll or verify it broadcasts ACTIVE 1 on its
 * events socket; this maps an overlay layer surface with a square over the sensor
 * (above the charging port). On FINGER DOWN everything else goes dark and the
 * sensor area white. Touches come from the bridge (it watches the touchscreen),
 * so the overlay says PASSIVE 1; its input region only takes the sensor area.
 *
 * KWin hides every surface but the greeter while locked, except ones allowed by
 * kde_lockscreen_overlay_v1, a restricted interface: KWin grants it to this
 * executable through X-KDE-Wayland-Interfaces in its .desktop file.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "kde-lockscreen-overlay-v1-client-protocol.h"

#define EVENTS "/run/gts7xl-fp/events.sock"
/* Panel in its native orientation: 2800x1752, sensor 13.3 mm from the
 * charging-port edge, vertically centred, 9.1 mm across */
#define PANEL_W 2800.0
#define PANEL_H 1752.0
#define PX_PER_MM (2800.0 / 267.0)
#define SENSOR_X (PANEL_W - 13.3 * PX_PER_MM)
#define SENSOR_Y (PANEL_H / 2)
#define SENSOR_D (9.1 * PX_PER_MM)

static struct wl_display *dpy;
static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *layer_shell;
static struct kde_lockscreen_overlay_v1 *lock_overlay;

static struct wl_surface *surf;
static struct zwlr_layer_surface_v1 *lsurf;
static struct wl_buffer *buf;
static int width, height;
static int active, lit;
static double sx, sy, sd;		/* sensor centre and size, surface coordinates */

static int ev_fd = -1;
static char line[256];
static size_t line_len;

static void sendline(const char *s)
{
	if (ev_fd >= 0 && write(ev_fd, s, strlen(s)) < 0)
		;
}

/* KScreen's rotation of the built-in panel: 1 none, 2 left, 4 inverted, 8 right */
static int rotation(void)
{
	FILE *p = popen("kscreen-doctor -o 2>/dev/null", "r");
	char l[512];
	int dsi = 0, rot = 1;

	if (!p)
		return 1;
	while (fgets(l, sizeof(l), p)) {
		char clean[512], *o = clean;

		for (char *c = l; *c && o < clean + sizeof(clean) - 1; c++) {
			if (*c == 0x1b) {		/* drop colour escapes */
				while (*c && *c != 'm')
					c++;
				if (!*c)
					break;
				continue;
			}
			*o++ = *c;
		}
		*o = 0;
		if (strstr(clean, "Output:"))
			dsi = strstr(clean, "DSI") != NULL;
		else if (dsi && strstr(clean, "Rotation:"))
			rot = atoi(strstr(clean, "Rotation:") + 9);
	}
	pclose(p);
	return rot;
}

static void place(void)
{
	double x, y, k;

	switch (rotation()) {
	case 2: x = PANEL_H - SENSOR_Y; y = SENSOR_X; break;		/* port at the bottom */
	case 4: x = PANEL_W - SENSOR_X; y = PANEL_H - SENSOR_Y; break;
	case 8: x = SENSOR_Y; y = PANEL_W - SENSOR_X; break;		/* port at the top */
	default: x = SENSOR_X; y = SENSOR_Y;
	}
	k = (width > height ? width : height) / PANEL_W;		/* surface px per panel px */
	sx = x * k;
	sy = y * k;
	sd = SENSOR_D * k;
}

static void buffer_release(void *data, struct wl_buffer *b)
{
	wl_buffer_destroy(b);
}

static const struct wl_buffer_listener buffer_listener = { .release = buffer_release };

static void draw(void)
{
	int stride = width * 4, size = stride * height, fd;
	uint32_t *px;
	struct wl_shm_pool *pool;
	struct wl_region *in;

	if (!lsurf || width <= 0 || height <= 0)
		return;
	fd = memfd_create("fpspot", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) < 0)
		return;
	px = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (px == MAP_FAILED) {
		close(fd);
		return;
	}
	/* premultiplied ARGB */
	if (lit) {
		double r = sd * 1.1;

		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++) {
				double d = hypot(x + 0.5 - sx, y + 0.5 - sy);

				px[y * width + x] = d <= r ? 0xffffffff : 0xd9000000;
			}
	} else {
		int h = (int)(sd / 2), x0 = (int)sx - h, y0 = (int)sy - h, b = 2;

		memset(px, 0, size);
		for (int y = y0; y < y0 + 2 * h; y++)
			for (int x = x0; x < x0 + 2 * h; x++) {
				int edge = x < x0 + b || x >= x0 + 2 * h - b || y < y0 + b || y >= y0 + 2 * h - b;

				if (x >= 0 && y >= 0 && x < width && y < height)
					px[y * width + x] = edge ? 0xd9d9d9d9 : 0x1a1a1a1a;
			}
	}
	munmap(px, size);
	pool = wl_shm_create_pool(shm, fd, size);
	buf = wl_shm_pool_create_buffer(pool, 0, width, height, stride, WL_SHM_FORMAT_ARGB8888);
	wl_buffer_add_listener(buf, &buffer_listener, NULL);
	wl_shm_pool_destroy(pool);
	close(fd);

	/* Input only on the sensor (lit: everywhere, the finger is down anyway) */
	in = wl_compositor_create_region(comp);
	if (lit) {
		wl_region_add(in, 0, 0, width, height);
	} else {
		int r = (int)(sd * 1.6);

		wl_region_add(in, (int)sx - r, (int)sy - r, 2 * r, 2 * r);
	}
	wl_surface_set_input_region(surf, in);
	wl_region_destroy(in);

	wl_surface_attach(surf, buf, 0, 0);
	wl_surface_damage_buffer(surf, 0, 0, width, height);
	wl_surface_commit(surf);
}

static void ls_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial, uint32_t w, uint32_t h)
{
	zwlr_layer_surface_v1_ack_configure(ls, serial);
	if ((int)w != width || (int)h != height || !buf) {
		width = w;
		height = h;
		place();
	}
	draw();
}

static void unmap(void);

static void ls_closed(void *data, struct zwlr_layer_surface_v1 *ls)
{
	unmap();
}

static const struct zwlr_layer_surface_v1_listener ls_listener = {
	.configure = ls_configure,
	.closed = ls_closed,
};

static void map(void)
{
	if (lsurf)
		return;
	surf = wl_compositor_create_surface(comp);
	lsurf = zwlr_layer_shell_v1_get_layer_surface(layer_shell, surf, NULL,
						      ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "gts7xl-fpspot");
	/* While unmapped, but after the role: KWin ignores it for a surface it has
	 * no window for yet */
	if (lock_overlay)
		kde_lockscreen_overlay_v1_allow(lock_overlay, surf);
	zwlr_layer_surface_v1_add_listener(lsurf, &ls_listener, NULL);
	zwlr_layer_surface_v1_set_anchor(lsurf, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
					 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
	zwlr_layer_surface_v1_set_exclusive_zone(lsurf, -1);
	zwlr_layer_surface_v1_set_keyboard_interactivity(lsurf, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
	width = height = 0;
	buf = NULL;
	wl_surface_commit(surf);
}

static void unmap(void)
{
	if (lsurf)
		zwlr_layer_surface_v1_destroy(lsurf);
	if (surf)
		wl_surface_destroy(surf);
	lsurf = NULL;
	surf = NULL;
	buf = NULL;
}

static void event(const char *l)
{
	if (!strcmp(l, "ACTIVE 1")) {
		active = 1;
		lit = 0;
		map();
		if (width)
			place();
	} else if (!strcmp(l, "ACTIVE 0")) {
		active = lit = 0;
		unmap();
	} else if (!strcmp(l, "FINGER DOWN") && active) {
		lit = 1;
		draw();
	} else if (!strcmp(l, "FINGER UP") && active) {
		lit = 0;
		draw();
	}
}

static void ev_connect(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };

	ev_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	strcpy(a.sun_path, EVENTS);
	if (connect(ev_fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
		close(ev_fd);
		ev_fd = -1;
		return;
	}
	line_len = 0;
	sendline("HELLO\nPASSIVE 1\n");
}

static void ev_read(void)
{
	char b[256];
	ssize_t n = read(ev_fd, b, sizeof(b));

	if (n <= 0) {
		close(ev_fd);
		ev_fd = -1;
		event("ACTIVE 0");
		return;
	}
	for (ssize_t i = 0; i < n; i++) {
		if (b[i] == '\n') {
			line[line_len] = 0;
			event(line);
			line_len = 0;
		} else if (line_len < sizeof(line) - 1) {
			line[line_len++] = b[i];
		}
	}
}

static void reg_global(void *data, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver)
{
	if (!strcmp(iface, wl_compositor_interface.name))
		comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (!strcmp(iface, wl_shm_interface.name))
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (!strcmp(iface, zwlr_layer_shell_v1_interface.name))
		layer_shell = wl_registry_bind(r, name, &zwlr_layer_shell_v1_interface, ver < 4 ? ver : 4);
	else if (!strcmp(iface, kde_lockscreen_overlay_v1_interface.name))
		lock_overlay = wl_registry_bind(r, name, &kde_lockscreen_overlay_v1_interface, 1);
}

static void reg_remove(void *data, struct wl_registry *r, uint32_t name)
{
}

static const struct wl_registry_listener reg_listener = { reg_global, reg_remove };

int main(void)
{
	dpy = wl_display_connect(NULL);
	if (!dpy) {
		fprintf(stderr, "fpspot-wl: no Wayland display\n");
		return 1;
	}
	wl_registry_add_listener(wl_display_get_registry(dpy), &reg_listener, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !shm || !layer_shell) {
		fprintf(stderr, "fpspot-wl: compositor lacks wlr-layer-shell\n");
		return 1;
	}
	if (!lock_overlay)
		fprintf(stderr, "fpspot-wl: no kde_lockscreen_overlay_v1, hidden while locked\n");

	for (;;) {
		struct pollfd p[2] = {
			{ wl_display_get_fd(dpy), POLLIN, 0 },
			{ ev_fd, POLLIN, 0 },
		};

		if (ev_fd < 0)
			ev_connect();
		p[1].fd = ev_fd;
		while (wl_display_prepare_read(dpy) != 0)
			wl_display_dispatch_pending(dpy);
		wl_display_flush(dpy);
		if (poll(p, 2, ev_fd < 0 ? 3000 : -1) < 0 && errno != EINTR) {
			wl_display_cancel_read(dpy);
			return 1;
		}
		if (p[0].revents & POLLIN) {
			if (wl_display_read_events(dpy) < 0)
				return 1;
		} else {
			wl_display_cancel_read(dpy);
		}
		if (wl_display_dispatch_pending(dpy) < 0)
			return 1;
		if (ev_fd >= 0 && (p[1].revents & (POLLIN | POLLHUP | POLLERR)))
			ev_read();
	}
}
