// SPDX-License-Identifier: MIT
/*
 * Stage 1 of the Tab S7+ installer: choose a Wi-Fi network by touch. Also the
 * power-on password screen for encrypted data, the rescue menu and the
 * charging screen of a powered-off tablet.
 * Draws on the firmware framebuffer, reads the touchscreen, drives wpa_supplicant.
 */
#include <dirent.h>
#include <fcntl.h>
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "font8x16.h"

#define SCALE 3
#define CW (8 * SCALE)
#define CH (16 * SCALE)
#define BG 0x101820
#define CARD 0x1b2a35
#define FG 0xf0f0f0
#define BTN 0x2f4858
#define ACC 0x1f8a70
#define WARN 0xd05050
#define MAXNET 8
#define IFACE "wlan0"

static unsigned char *fb;
static int fbw, fbh, stride;
static int touch_fd = -1, ax_min, ax_max, ay_min, ay_max;
static char status[160];

struct btn { int x, y, w, h; };
static int hit(const struct btn *b, int x, int y)
{
	return x >= b->x && x < b->x + b->w && y >= b->y && y < b->y + b->h;
}

static int fb_size;
static int drm_fd = -1;
static unsigned char *scanout;
static unsigned int fb_id;
/* Kept to switch the panel off and back on in charger mode */
static struct drm_mode_crtc crtc_on;
static unsigned int crtc_conn;

/* Drawing happens in private memory; only finished pictures reach the screen */
static void flush_frame(void)
{
	struct drm_mode_fb_dirty_cmd d = { .fb_id = fb_id };

	ioctl(drm_fd, DRM_IOCTL_MODE_DIRTYFB, &d);
}

static void present(void)
{
	memcpy(scanout, fb, fb_size);
	flush_frame();
}

static void rect(int x, int y, int w, int h, unsigned c)
{
	for (int j = y; j < y + h && j < fbh; j++) {
		unsigned *p = (unsigned *)(fb + j * stride);
		for (int i = x; i < x + w && i < fbw; i++)
			p[i] = c;
	}
}

static void text(int x, int y, const char *s, unsigned c)
{
	for (; *s; s++, x += CW) {
		const unsigned char *g = font_8x16 + (unsigned char)*s * 16;
		for (int r = 0; r < 16; r++)
			for (int b = 0; b < 8; b++)
				if (g[r] & (0x80 >> b))
					rect(x + b * SCALE, y + r * SCALE, SCALE, SCALE, c);
	}
}

/* Filled rectangle with round corners, drawn against the background colour */
static void rrect(int x, int y, int w, int h, int r, unsigned c)
{
	if (r > h / 2) r = h / 2;
	rect(x, y + r, w, h - 2 * r, c);
	for (int j = 0; j < r; j++) {
		int dy = r - j, in = 0;
		while ((in * in + dy * dy) < r * r) in++;
		int cut = r - in;
		rect(x + cut, y + j, w - 2 * cut, 1, c);
		rect(x + cut, y + h - 1 - j, w - 2 * cut, 1, c);
	}
}

static void button(const struct btn *b, const char *s, unsigned c)
{
	rrect(b->x, b->y, b->w, b->h, 28, c);
	int len = strlen(s);
	text(b->x + (b->w - len * CW) / 2, b->y + (b->h - CH) / 2, s, FG);
}

static int run(char *const argv[])
{
	pid_t p = fork();
	int st = -1;
	if (!p) {
		int n = open("/dev/null", O_RDWR);
		dup2(n, 0); dup2(n, 1); dup2(n, 2);
		execvp(argv[0], argv);
		_exit(127);
	}
	waitpid(p, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* Run a command and keep its output, with no shell involved */
static int capture(char *const argv[], char *out, int max)
{
	int fd[2];
	if (pipe(fd))
		return -1;
	pid_t p = fork();
	if (!p) {
		dup2(fd[1], 1); close(fd[0]); close(fd[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(fd[1]);
	int n = 0, r;
	while (n < max - 1 && (r = read(fd[0], out + n, max - 1 - n)) > 0)
		n += r;
	out[n] = 0;
	close(fd[0]);
	waitpid(p, NULL, 0);
	return n;
}

/* Drive the panel through DRM, the same path a desktop uses */
static int setup_card(const char *path)
{
	struct drm_mode_card_res res = { 0 };
	unsigned int conns[8], crtcs[8], encs[8];
	/* Child processes must not keep the screen, or the next program cannot take it */
	int fd = open(path, O_RDWR | O_CLOEXEC);

	if (fd < 0 || ioctl(fd, DRM_IOCTL_SET_MASTER, 0) || ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res) ||
	    !res.count_connectors || res.count_connectors > 8 || res.count_crtcs > 8 || res.count_encoders > 8)
		goto fail;
	res.connector_id_ptr = (unsigned long)conns;
	res.crtc_id_ptr = (unsigned long)crtcs;
	res.encoder_id_ptr = (unsigned long)encs;
	res.count_fbs = 0;
	if (ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res))
		goto fail;

	for (unsigned i = 0; i < res.count_connectors; i++) {
		struct drm_mode_get_connector c = { .connector_id = conns[i] };
		struct drm_mode_modeinfo modes[8];
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || !c.count_modes || c.connection != 1)
			continue;
		if (c.count_modes > 8)
			c.count_modes = 8;
		unsigned nm = c.count_modes;
		c.modes_ptr = (unsigned long)modes;
		c.count_props = 0;
		c.count_encoders = 0;
		if (ioctl(fd, DRM_IOCTL_MODE_GETCONNECTOR, &c) || c.count_modes < nm)
			continue;
		/* 60Hz is the mode tested the most on this panel */
		struct drm_mode_modeinfo *m = &modes[0];
		for (unsigned j = 0; j < nm; j++)
			if (modes[j].vrefresh == 60)
				m = &modes[j];
		struct drm_mode_create_dumb cr = { .height = m->vdisplay, .width = m->hdisplay, .bpp = 32 };
		if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &cr))
			goto fail;
		struct drm_mode_fb_cmd fc = { .width = cr.width, .height = cr.height, .pitch = cr.pitch,
					      .bpp = 32, .depth = 24, .handle = cr.handle };
		if (ioctl(fd, DRM_IOCTL_MODE_ADDFB, &fc))
			goto fail;
		struct drm_mode_map_dumb mp = { .handle = cr.handle };
		if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mp))
			goto fail;
		scanout = mmap(NULL, cr.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mp.offset);
		if (scanout == MAP_FAILED)
			goto fail;
		memset(scanout, 0, cr.size);
		struct drm_mode_crtc sc = { .set_connectors_ptr = (unsigned long)&conns[i], .count_connectors = 1,
					    .crtc_id = crtcs[0], .fb_id = fc.fb_id, .mode_valid = 1, .mode = *m };
		if (ioctl(fd, DRM_IOCTL_MODE_SETCRTC, &sc))
			goto fail;
		crtc_conn = conns[i]; crtc_on = sc;
		drm_fd = fd; fb_id = fc.fb_id;
		fbw = cr.width; fbh = cr.height; stride = cr.pitch;
		return 1;
	}
fail:
	if (fd >= 0)
		close(fd);
	return 0;
}

static int has_connector(int card)
{
	char want[16];
	int n = snprintf(want, sizeof(want), "card%d-", card), found = 0;
	DIR *d = opendir("/sys/class/drm");
	struct dirent *e;

	if (!d)
		return 0;
	while ((e = readdir(d)))
		if (!strncmp(e->d_name, want, n))
			found = 1;
	closedir(d);
	return found;
}

static void open_fb(void)
{
	/* The driver can arrive a little after this program starts */
	for (int t = 0; t < 20; t++) {
		for (int i = 0; i < 4; i++) {
			char p[32];
			snprintf(p, sizeof(p), "/dev/dri/card%d", i);
			/* Opening the GPU-only card would start its firmware load */
			if (has_connector(i) && setup_card(p))
				goto found;
		}
		sleep(1);
	}
	exit(10);
found:
	fb_size = stride * fbh;
	fb = malloc(fb_size);
	if (!fb)
		exit(11);
}

static void open_touch(void)
{
	for (int i = 0; i < 32; i++) {
		char p[40], n[80] = "";
		struct input_absinfo a;
		snprintf(p, sizeof(p), "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		ioctl(fd, EVIOCGNAME(sizeof(n)), n);
		if (strstr(n, "Touchscreen") && !ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &a)) {
			ax_min = a.minimum; ax_max = a.maximum;
			ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &a);
			ay_min = a.minimum; ay_max = a.maximum;
			touch_fd = fd;
			return;
		}
		close(fd);
	}
}

/* A finger lifted since the last call: 1 with screen coordinates */
static int read_tap(int *sx, int *sy)
{
	static int rx, ry;
	struct input_event e;

	while (read(touch_fd, &e, sizeof(e)) == sizeof(e)) {
		if (e.type == EV_ABS && e.code == ABS_MT_POSITION_X)
			rx = e.value;
		else if (e.type == EV_ABS && e.code == ABS_MT_POSITION_Y)
			ry = e.value;
		else if (e.type == EV_KEY && e.code == BTN_TOUCH && !e.value) {
			*sx = (long)(rx - ax_min) * fbw / (ax_max - ax_min + 1);
			*sy = (long)(ry - ay_min) * fbh / (ay_max - ay_min + 1);
			return 1;
		}
	}
	return 0;
}

/* Wait for a finger to lift. Returns 1 with screen coordinates, 0 on timeout */
static int wait_tap(int *sx, int *sy, int timeout_ms)
{
	int waited = 0;

	present();
	for (;;) {
		if (read_tap(sx, sy))
			return 1;
		flush_frame();
		usleep(30000);
		waited += 30;
		if (timeout_ms && waited >= timeout_ms)
			return 0;
	}
}

/* Hardware keyboards (pogo cover, USB), rescanned while typing so a late plug works */
#define MAXKBD 4
static int kbd_fd[MAXKBD], nkbd, kbd_shift, kbd_layout;

static void open_keyboards(void)
{
	for (int i = 0; i < nkbd; i++)
		close(kbd_fd[i]);
	nkbd = 0;
	for (int i = 0; i < 32 && nkbd < MAXKBD; i++) {
		char p[40];
		unsigned char keys[KEY_MAX / 8 + 1] = { 0 };
		snprintf(p, sizeof(p), "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keys)), keys) >= 0 &&
		    (keys[KEY_A / 8] & (1 << (KEY_A % 8))) && (keys[KEY_ENTER / 8] & (1 << (KEY_ENTER % 8))))
			kbd_fd[nkbd++] = fd;
		else
			close(fd);
	}
}

/* Hardware keyboard layouts for the installer, by key code; only ASCII is typeable here */
static const struct { const char *id; const char *map[2]; } kbd_layouts[] = {
	{ "us", { "\0\033" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ",
		"\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 " } },
	{ "gb", { "\0\033" "1234567890-=\b\tqwertyuiop[]\n\0asdfghjkl;'`\0#zxcvbnm,./\0*\0 ",
		"\0\033!\"\0$%^&*()_+\b\tQWERTYUIOP{}\n\0ASDFGHJKL:@\0\0~ZXCVBNM<>?\0*\0 " } },
	{ "de", { "\0\033" "1234567890\0\0\b\tqwertzuiop\0+\n\0asdfghjkl\0\0^\0#yxcvbnm,.-\0*\0 ",
		"\0\033!\"\0$%&/()=?`\b\tQWERTZUIOP\0*\n\0ASDFGHJKL\0\0\0\0'YXCVBNM;:_\0*\0 " } },
	{ "ch", { "\0\033" "1234567890'^\b\tqwertzuiop\0\0\n\0asdfghjkl\0\0\0\0$yxcvbnm,.-\0*\0 ",
		"\0\033+\"*\0%&/()=?`\b\tQWERTZUIOP\0!\n\0ASDFGHJKL\0\0\0\0\0YXCVBNM;:_\0*\0 " } },
	{ "fr", { "\0\033&\0\"'(-\0_\0\0)=\b\tazertyuiop^$\n\0qsdfghjklm\0\0\0*wxcvbn,;:!\0*\0 ",
		"\0\033" "1234567890\0+\b\tAZERTYUIOP\0\0\n\0QSDFGHJKLM%\0\0\0WXCVBN?./\0\0*\0 " } },
	{ "es", { "\0\033" "1234567890'\0\b\tqwertyuiop`+\n\0asdfghjkl\0\0\0\0\0zxcvbnm,.-\0*\0 ",
		"\0\033!\"\0$%&/()=?\0\b\tQWERTYUIOP^*\n\0ASDFGHJKL\0\0\0\0\0ZXCVBNM;:_\0*\0 " } },
	{ "it", { "\0\033" "1234567890'\0\b\tqwertyuiop\0+\n\0asdfghjkl\0\0\\\0\0zxcvbnm,.-\0*\0 ",
		"\0\033!\"\0$%&/()=?^\b\tQWERTYUIOP\0*\n\0ASDFGHJKL\0\0|\0\0ZXCVBNM;:_\0*\0 " } },
	{ "br", { "\0\033" "1234567890-=\b\tqwertyuiop\0[\n\0asdfghjkl\0~'\0]zxcvbnm,.;\0*\0 ",
		"\0\033!@#$%\0&*()_+\b\tQWERTYUIOP`{\n\0ASDFGHJKL\0^\"\0}ZXCVBNM<>:\0*\0 " } },
	{ "se", { "\0\033" "1234567890+\0\b\tqwertyuiop\0\0\n\0asdfghjkl\0\0\0\0'zxcvbnm,.-\0*\0 ",
		"\0\033!\"#\0%&/()=?`\b\tQWERTYUIOP\0^\n\0ASDFGHJKL\0\0\0\0*ZXCVBNM;:_\0*\0 " } },
	{ "tr", { "\0\033" "1234567890*-\b\tqwertyu\0op\0\0\n\0asdfghjkl\0i\"\0,zxcvbnm\0\0.\0*\0 ",
		"\0\033!'^+%&/()=?_\b\tQWERTYUIOP\0\0\n\0ASDFGHJKL\0\0\0\0;ZXCVBNM\0\0:\0*\0 " } },
};

/* A character typed on a hardware keyboard, or 0 */
static int read_key(void)
{
	struct input_event e;

	for (int i = 0; i < nkbd; i++) {
		while (read(kbd_fd[i], &e, sizeof(e)) == sizeof(e)) {
			if (e.type != EV_KEY)
				continue;
			if (e.code == KEY_LEFTSHIFT || e.code == KEY_RIGHTSHIFT) {
				kbd_shift = !!e.value;
				continue;
			}
			if (!e.value || e.code > KEY_SPACE)
				continue;
			int c = (unsigned char)kbd_layouts[kbd_layout].map[kbd_shift][e.code];
			if (c)
				return c;
		}
	}
	return 0;
}

/* Wait for a tap (returns 1) or a typed character (returns 2, in *key) */
static int wait_input(int *sx, int *sy, int *key)
{
	present();
	open_keyboards();
	for (int n = 0;; n++) {
		if ((*key = read_key()))
			return 2;
		if (read_tap(sx, sy))
			return 1;
		flush_frame();
		usleep(30000);
		if (n % 33 == 32)
			open_keyboards();
	}
}

/* Is volume up held right now? Used at boot to open the installer on request */
static int volup_held(void)
{
	/* The keys driver can probe after the disk: wait up to 3 s for a volume key */
	for (int t = 0, found = 0; t < 30 && !found; t++) {
		for (int i = 0; i < 32 && !found; i++) {
			char p[40];
			unsigned char bits[KEY_MAX / 8 + 1] = { 0 };
			snprintf(p, sizeof(p), "/dev/input/event%d", i);
			int fd = open(p, O_RDONLY | O_CLOEXEC);
			if (fd < 0)
				continue;
			if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) >= 0 &&
			    (bits[KEY_VOLUMEUP / 8] & (1 << (KEY_VOLUMEUP % 8))))
				found = 1;
			close(fd);
		}
		if (!found)
			usleep(100000);
	}
	for (int i = 0; i < 32; i++) {
		char p[40];
		unsigned char keys[KEY_MAX / 8 + 1] = { 0 };
		snprintf(p, sizeof(p), "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			continue;
		int r = ioctl(fd, EVIOCGKEY(sizeof(keys)), keys);
		close(fd);
		if (r >= 0 && (keys[KEY_VOLUMEUP / 8] & (1 << (KEY_VOLUMEUP % 8))))
			return 1;
	}
	return 0;
}

static void wifi_start(void)
{
	static char *up[] = { "ip", "link", "set", IFACE, "up", NULL };
	static char *wpa[] = { "wpa_supplicant", "-B", "-i", IFACE, "-c", "/tmp/wpa.conf", NULL };
	FILE *f = fopen("/tmp/wpa.conf", "w");
	if (f) {
		fputs("ctrl_interface=/run/wpa\nupdate_config=0\n", f);
		fclose(f);
	}
	mkdir("/run", 0755);
	run(up);
	run(wpa);
}

struct net { char ssid[64]; int level; int open; };
static struct net nets[MAXNET];
static int nnets;

static void wifi_scan(void)
{
	static char *scan[] = { "wpa_cli", "-p", "/run/wpa", "-i", IFACE, "scan", NULL };
	static char *res[] = { "wpa_cli", "-p", "/run/wpa", "-i", IFACE, "scan_results", NULL };
	static char buf[16384];
	char *line, *save;

	run(scan);
	sleep(4);
	capture(res, buf, sizeof(buf));
	nnets = 0;
	line = strtok_r(buf, "\n", &save); /* header */
	while ((line = strtok_r(NULL, "\n", &save))) {
		char *bssid = line, *freq = strchr(bssid, '\t'), *lvl, *flags, *ssid;
		if (!freq) continue;
		lvl = strchr(freq + 1, '\t'); if (!lvl) continue;
		flags = strchr(lvl + 1, '\t'); if (!flags) continue;
		ssid = strchr(flags + 1, '\t'); if (!ssid) continue;
		*flags = 0; *ssid++ = 0;
		if (!*ssid) continue;
		int lv = atoi(lvl + 1), dup = 0;
		for (int i = 0; i < nnets; i++)
			if (!strcmp(nets[i].ssid, ssid)) {
				dup = 1;
				if (lv > nets[i].level) nets[i].level = lv;
			}
		if (dup || nnets == MAXNET) continue;
		snprintf(nets[nnets].ssid, sizeof(nets[0].ssid), "%s", ssid);
		nets[nnets].level = lv;
		nets[nnets].open = !strstr(flags + 1, "WPA") && !strstr(flags + 1, "RSN") && !strstr(flags + 1, "SAE");
		nnets++;
	}
}

/*
 * Saved networks, "<SSID hex> <passphrase hex>" per line in /tmp/saved-wifi.
 * The initramfs fills it from userdata (read only); a successful join updates
 * it, and stage 2 writes it back after formatting. Passphrases are never logged.
 */
#define MAXSAVED 16
struct saved { char ssid[64]; char pw[64]; int bad; };
static struct saved saved[MAXSAVED];
static int nsaved;

static int unhex(const char *h, char *out, int max)
{
	int n = 0;
	unsigned v;

	while (h[0] && h[1] && n < max - 1) {
		if (sscanf(h, "%2x", &v) != 1)
			return -1;
		out[n++] = (char)v;
		h += 2;
	}
	out[n] = 0;
	return *h ? -1 : n;
}

static void put_hex(FILE *f, const char *s)
{
	for (; *s; s++)
		fprintf(f, "%02x", (unsigned char)*s);
}

static void saved_load(void)
{
	FILE *f = fopen("/tmp/saved-wifi", "r");
	char l[400];

	nsaved = 0;
	if (!f)
		return;
	while (nsaved < MAXSAVED && fgets(l, sizeof(l), f)) {
		char *sp, *a = strtok_r(l, " \n", &sp), *b = strtok_r(NULL, " \n", &sp);
		struct saved *w = &saved[nsaved];

		if (!a || unhex(a, w->ssid, sizeof(w->ssid)) <= 0)
			continue;
		w->pw[0] = 0;
		if (b && unhex(b, w->pw, sizeof(w->pw)) < 0)
			continue;
		w->bad = 0;
		nsaved++;
	}
	fclose(f);
}

static void saved_store(void)
{
	mode_t old = umask(077);
	FILE *f = fopen("/tmp/saved-wifi", "w");

	umask(old);
	if (!f)
		return;
	for (int i = 0; i < nsaved; i++) {
		put_hex(f, saved[i].ssid);
		fputc(' ', f);
		put_hex(f, saved[i].pw);
		fputc('\n', f);
	}
	fclose(f);
}

static struct saved *saved_find(const char *ssid)
{
	for (int i = 0; i < nsaved; i++)
		if (!strcmp(saved[i].ssid, ssid))
			return &saved[i];
	return NULL;
}

/* The network that just worked goes first, so it is tried first next time */
static void saved_put(const char *ssid, const char *pw)
{
	struct saved w = { 0 };
	int i;

	snprintf(w.ssid, sizeof(w.ssid), "%s", ssid);
	snprintf(w.pw, sizeof(w.pw), "%s", pw);
	for (i = 0; i < nsaved && strcmp(saved[i].ssid, ssid); i++)
		;
	if (i == nsaved && nsaved < MAXSAVED)
		nsaved++;
	if (i == MAXSAVED)
		i = MAXSAVED - 1;
	memmove(&saved[1], &saved[0], i * sizeof(saved[0]));
	saved[0] = w;
	saved_store();
	memset(&w, 0, sizeof(w));
}

static const char *const rows[2][4] = {
	{ "1234567890-=", "qwertyuiop[]", "asdfghjkl;'", "zxcvbnm,./\\" },
	{ "!@#$%^&*()_+", "QWERTYUIOP{}", "ASDFGHJKL:\"", "ZXCVBNM<>?|" },
};

/* Returns 1 with the text in out, 0 if cancelled. Characters are never logged. */
static int keyboard(const char *title, const char *ok, int show, char *out, int max)
{
	int shift = 0, len = 0;
	const int kw = 200, kh = 170, x0 = 100, y0 = 380;
	struct btn bshift = { x0, y0 + 4 * kh, 300, kh - 10 }, bspace = { x0 + 310, y0 + 4 * kh, 800, kh - 10 };
	struct btn bback = { x0 + 1120, y0 + 4 * kh, 300, kh - 10 }, bshow = { x0 + 1430, y0 + 4 * kh, 300, kh - 10 };
	struct btn bok = { fbw - 500, 60, 400, 140 }, bcancel = { fbw - 950, 60, 400, 140 };
	out[0] = 0;
	for (;;) {
		char shown[128];
		rect(0, 0, fbw, fbh, BG);
		text(100, 60, title, FG);
		for (int i = 0; i < len && i < 100; i++)
			shown[i] = show ? out[i] : '*';
		shown[len < 100 ? len : 100] = 0;
		rect(90, 220, fbw - 180, 110, BTN);
		text(120, 250, shown, FG);
		button(&bok, ok, ACC);
		button(&bcancel, "Back", BTN);
		for (int r = 0; r < 4; r++) {
			const char *row = rows[shift][r];
			for (int c = 0; row[c]; c++) {
				struct btn k = { x0 + c * kw, y0 + r * kh, kw - 10, kh - 10 };
				char t[2] = { row[c], 0 };
				button(&k, t, BTN);
			}
		}
		button(&bshift, shift ? "abc" : "Shift", BTN);
		button(&bspace, "Space", BTN);
		button(&bback, "Delete", WARN);
		button(&bshow, show ? "Hide" : "Show", BTN);

		int x, y, key;
		if (wait_input(&x, &y, &key) == 2) {
			if (key == '\n') return 1;
			if (key == 033) return 0;
			if (key == '\b') { if (len) out[--len] = 0; }
			else if (key >= ' ' && len < max - 1) { out[len++] = key; out[len] = 0; }
			continue;
		}
		if (hit(&bok, x, y)) return 1;
		if (hit(&bcancel, x, y)) return 0;
		if (hit(&bshift, x, y)) { shift = !shift; continue; }
		if (hit(&bshow, x, y)) { show = !show; continue; }
		if (hit(&bback, x, y)) { if (len) out[--len] = 0; continue; }
		if (hit(&bspace, x, y)) { if (len < max - 1) { out[len++] = ' '; out[len] = 0; } continue; }
		for (int r = 0; r < 4; r++) {
			const char *row = rows[shift][r];
			if (y < y0 + r * kh || y >= y0 + (r + 1) * kh)
				continue;
			int c = (x - x0) / kw;
			if (x >= x0 && c < (int)strlen(row) && len < max - 1) {
				out[len++] = row[c];
				out[len] = 0;
			}
		}
	}
}

static int wifi_connect(const struct net *n, const char *pw)
{
	static char *down[] = { "killall", "wpa_supplicant", NULL };
	static char *wpa[] = { "wpa_supplicant", "-B", "-i", IFACE, "-c", "/tmp/wpa.conf", NULL };
	static char *st[] = { "wpa_cli", "-p", "/run/wpa", "-i", IFACE, "status", NULL };
	static char *dh[] = { "udhcpc", "-n", "-q", "-t", "6", "-i", IFACE, NULL };
	static char *addr[] = { "ip", "-4", "-o", "addr", "show", IFACE, NULL };
	static char buf[2048];
	FILE *f;

	run(down);
	usleep(500000);
	/* The network name is stored as hex, so it needs no escaping */
	f = fopen("/tmp/wpa.conf", "w");
	if (!f) return -1;
	chmod("/tmp/wpa.conf", 0600);
	fputs("ctrl_interface=/run/wpa\nupdate_config=0\nnetwork={\n  ssid=", f);
	for (const char *s = n->ssid; *s; s++) fprintf(f, "%02x", (unsigned char)*s);
	fputs("\n  scan_ssid=1\n", f);
	if (n->open) {
		fputs("  key_mgmt=NONE\n", f);
	} else {
		fputs("  key_mgmt=WPA-PSK SAE\n  ieee80211w=1\n  psk=\"", f);
		fputs(pw, f);
		fputs("\"\n", f);
	}
	fputs("}\n", f);
	fclose(f);
	run(wpa);
	for (int i = 0; i < 30; i++) {
		sleep(1);
		capture(st, buf, sizeof(buf));
		if (strstr(buf, "wpa_state=COMPLETED"))
			break;
		if (i == 29)
			return -2;
	}
	if (run(dh))
		return -3;
	capture(addr, buf, sizeof(buf));
	char *a = strstr(buf, "inet ");
	if (a) {
		a += 5;
		char *e = strchr(a, ' ');
		if (e) *e = 0;
		snprintf(status, sizeof(status), "Connected: %s", a);
	}
	return 0;
}

static const char *const REBOOT[] = { "reboot", "-f", NULL };

static void header(const char *title)
{
	rect(0, 0, fbw, fbh, BG);
	text(100, 60, title, FG);
	rect(100, 125, fbw - 200, 4, ACC);
}

static void progress_bar(int y, int percent)
{
	char t[16];
	if (percent < 0) percent = 0;
	if (percent > 100) percent = 100;
	rrect(100, y, fbw - 200, 70, 35, CARD);
	if (percent)
		rrect(100, y, 70 + (fbw - 270) * percent / 100, 70, 35, ACC);
	snprintf(t, sizeof(t), "%d%%", percent);
	text(fbw / 2 - (int)strlen(t) * CW / 2, y + 11, t, FG);
}

static void close_screen(void)
{
	ioctl(drm_fd, DRM_IOCTL_DROP_MASTER, 0);
	close(drm_fd);
	drm_fd = -1;
	if (touch_fd >= 0)
		close(touch_fd);
	touch_fd = -1;
}

/* Download the installer built with this boot image, then hand the screen to it */
static int fetch_installer(void)
{
	static char *fetch[] = { "sh", "/fetch.sh", NULL };
	static char *go[] = { "sh", "/s2start.sh", NULL };

	long want = 0;
	FILE *sz = fopen("/stage2.size", "r");
	if (sz) {
		if (fscanf(sz, "%ld", &want) != 1)
			want = 0;
		fclose(sz);
	}
	pid_t pid = fork();
	if (!pid) {
		int n = open("/tmp/fetch.log", O_WRONLY | O_CREAT | O_TRUNC, 0600);
		if (n >= 0) {
			dup2(n, 1);
			dup2(n, 2);
			close(n);
		}
		execvp(fetch[0], fetch);
		_exit(127);
	}
	int st = 0, r = -1;
	for (;;) {
		struct stat f;
		long have = stat("/s2/stage2.tar.gz", &f) ? 0 : f.st_size;
		header("Galaxy Tab S7+ Linux installer");
		text(100, 220, "Downloading the installer", FG);
		progress_bar(340, want ? (int)(have * 100 / want) : 0);
		present();
		usleep(300000);
		if (waitpid(pid, &st, WNOHANG) == pid) {
			r = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
			break;
		}
	}
	if (r) {
		char why[120] = "";
		FILE *e = fopen("/tmp/fetch.err", "r");
		if (e) {
			if (!fgets(why, sizeof(why), e))
				why[0] = 0;
			fclose(e);
			why[strcspn(why, "\n")] = 0;
		}
		snprintf(status, sizeof(status), "%s%s%.110s", r == 2 ? "Installer download is damaged" : "Could not download the installer",
			 why[0] ? ": " : "", why);
		return r;
	}
	close_screen();
	run(go);
	open_fb();
	open_touch();
	snprintf(status, sizeof(status), "Installer stopped");
	return 1;
}

static int ask(const char *a, const char *b, const char *c, const char *yes, const char *no, unsigned yes_col)
{
	const struct btn by = { fbw - 900, fbh - 220, 800, 170 }, bn = { 100, fbh - 220, 600, 170 };

	header("Galaxy Tab S7+ Linux installer");
	if (a) text(100, 220, a, FG);
	if (b) text(100, 320, b, FG);
	if (c) text(100, 420, c, FG);
	button(&by, yes, yes_col);
	if (no) button(&bn, no, BTN);
	for (;;) {
		int x, y;
		wait_tap(&x, &y, 0);
		if (hit(&by, x, y)) return 1;
		if (no && hit(&bn, x, y)) return 0;
	}
}

static int valid_user(const char *u)
{
	if (!*u || !((*u >= 'a' && *u <= 'z') || *u == '_') || strlen(u) > 31)
		return 0;
	for (; *u; u++)
		if (!((*u >= 'a' && *u <= 'z') || (*u >= '0' && *u <= '9') || *u == '_' || *u == '-'))
			return 0;
	return 1;
}

static const struct { const char *id, *name, *about; } desktops[] = {
	{ "gnome", "GNOME", "Tested on this tablet. Recommended." },
	{ "kde", "KDE Plasma", "Classic desktop." },
	{ "kde-mobile", "KDE Plasma Mobile", "Touch first. Can feel slow." },
	{ NULL, "Phosh", "GNOME based, touch first. Crashes on this tablet for now." },
	{ NULL, "ztOS", "Windows Phone style, on Arch. Port not ready yet." },
};

static const char *choose_desktop(void)
{
	const int n = sizeof(desktops) / sizeof(desktops[0]);
	struct btn b[5];

	header("Choose a desktop");
	for (int i = 0; i < n; i++) {
		char l[120];
		unsigned name = desktops[i].id ? FG : 0x6c7a85;
		b[i] = (struct btn){ 100, 160 + i * 310, fbw - 200, 285 };
		rrect(b[i].x, b[i].y, b[i].w, b[i].h, 36, CARD);
		text(150, b[i].y + 70, desktops[i].name, name);
		snprintf(l, sizeof(l), "%s", desktops[i].about);
		text(150, b[i].y + 160, l, desktops[i].id ? 0xa8b8c4 : 0x6c7a85);
	}
	for (;;) {
		int x, y;
		wait_tap(&x, &y, 0);
		for (int i = 0; i < n; i++)
			if (desktops[i].id && hit(&b[i], x, y))
				return desktops[i].id;
	}
}

/* Locale, and the keyboard that goes with it by default */
static const struct { const char *name, *locale, *kbd; } languages[] = {
	{ "English (US)", "en_US.UTF-8", "us" }, { "English (UK)", "en_GB.UTF-8", "gb" },
	{ "Deutsch", "de_DE.UTF-8", "de" }, { "Francais", "fr_FR.UTF-8", "fr" },
	{ "Espanol", "es_ES.UTF-8", "es" }, { "Italiano", "it_IT.UTF-8", "it" },
	{ "Nederlands", "nl_NL.UTF-8", "us" }, { "Polski", "pl_PL.UTF-8", "pl" },
	{ "Portugues (Brasil)", "pt_BR.UTF-8", "br" }, { "Svenska", "sv_SE.UTF-8", "se" },
	{ "Turkce", "tr_TR.UTF-8", "tr" }, { "Russkiy", "ru_RU.UTF-8", "ru" },
};

/* XKB layout, console keymap, and the installer's own map for a hardware keyboard */
static const struct { const char *id, *name, *xkb, *console, *installer; } keyboards[] = {
	{ "us", "English (US)", "us", "us", "us" }, { "gb", "English (UK)", "gb", "uk", "gb" },
	{ "de", "German", "de", "de-latin1", "de" }, { "ch", "Swiss German", "ch", "sg", "ch" },
	{ "fr", "French", "fr", "fr-latin9", "fr" }, { "es", "Spanish", "es", "es", "es" },
	{ "it", "Italian", "it", "it", "it" }, { "br", "Portuguese (Brazil)", "br", "br-abnt2", "br" },
	{ "se", "Swedish", "se", "sv-latin1", "se" }, { "pl", "Polish", "pl", "pl", "us" },
	{ "tr", "Turkish", "tr", "trq", "tr" }, { "ru", "Russian (and US)", "us,ru", "us", "us" },
};

/* Two columns of choices; the suggested one is highlighted. Returns its index. */
static int choose_grid(const char *title, const char *const *names, int n, int suggested)
{
	const int rows = (n + 1) / 2, gap = 24, top = 170;
	const int w = (fbw - 200 - gap) / 2, h = (fbh - top - 60) / rows - gap;
	struct btn b[16];

	header(title);
	for (int i = 0; i < n; i++) {
		b[i] = (struct btn){ 100 + (i % 2) * (w + gap), top + (i / 2) * (h + gap), w, h };
		button(&b[i], names[i], i == suggested ? ACC : BTN);
	}
	for (;;) {
		int x, y;
		wait_tap(&x, &y, 0);
		for (int i = 0; i < n; i++)
			if (hit(&b[i], x, y))
				return i;
	}
}

static int choose_language(void)
{
	const char *names[16];
	const int n = sizeof(languages) / sizeof(languages[0]);

	for (int i = 0; i < n; i++)
		names[i] = languages[i].name;
	return choose_grid("Choose a language", names, n, 0);
}

static int choose_keyboard(int language)
{
	const char *names[16];
	const int n = sizeof(keyboards) / sizeof(keyboards[0]);
	int suggested = 0;

	for (int i = 0; i < n; i++) {
		names[i] = keyboards[i].name;
		if (!strcmp(keyboards[i].id, languages[language].kbd))
			suggested = i;
	}
	int k = choose_grid("Choose a keyboard layout", names, n, suggested);
	/* From here on a hardware keyboard types what its keys say */
	for (int i = 0; i < (int)(sizeof(kbd_layouts) / sizeof(kbd_layouts[0])); i++)
		if (!strcmp(kbd_layouts[i].id, keyboards[k].installer))
			kbd_layout = i;
	return k;
}

static int stage2(void)
{
	static char user[33], p1[64], p2[64], line[160];

	open_fb();
	open_touch();
	if (touch_fd < 0)
		return 2;
	for (;;) {
		if (ask("This installs Arch Linux on this tablet.", "Your firmware is copied from this tablet on first boot.",
			"You need Wi-Fi for the whole install, about 2 GB.", "Continue", "Reboot", ACC))
			break;
		sync();
		run((char *const *)REBOOT);
	}
	const char *desktop = choose_desktop();
	const int language = choose_language();
	const int kbd = choose_keyboard(language);

	for (;;) {
		if (!keyboard("Choose a user name: lowercase and digits", "Next", 1, user, sizeof(user)))
			continue;
		char copy[33];
		snprintf(copy, sizeof(copy), "%s", user);
		if (strcmp(copy, "root") && valid_user(copy))
			break;
		ask("That name is not allowed.", "Use lowercase letters, digits, - and _.", "It must start with a letter.", "Try again", NULL, ACC);
	}
	for (;;) {
		if (!keyboard("Choose a password", "Next", 0, p1, sizeof(p1)) || !*p1)
			continue;
		if (!keyboard("Type the password again", "Next", 0, p2, sizeof(p2)))
			continue;
		if (!strcmp(p1, p2))
			break;
		ask("The passwords did not match.", NULL, NULL, "Try again", NULL, ACC);
	}
	memset(p2, 0, sizeof(p2));
	/* The login password also unlocks the data at power on */
	const int encrypt = ask("Encrypt this tablet's data?", "Your password is asked at every start, then you are logged in.",
				"Without the password nothing on it can be read. It cannot be recovered.", "Encrypt", "Don't encrypt", ACC);
	if (access("/dry", F_OK)) {
		snprintf(line, sizeof(line), "User: %s", user);
		if (!ask("THIS ERASES EVERYTHING ON THIS TABLET'S DATA PARTITION.", "Android apps, photos and files on it will be gone.", line,
			 "Erase and install", "Reboot", WARN)) {
			sync();
			run((char *const *)REBOOT);
		}
	}
	FILE *f = fopen("/tmp/choices", "w");
	if (!f)
		return 3;
	chmod("/tmp/choices", 0600);
	fprintf(f, "DESKTOP=%s\nLOCALE=%s\nXKB=%s\nKEYMAP=%s\nENCRYPT=%d\nKBD_ID=%s\nNEW_USER=%s\nNEW_PASS='", desktop,
		languages[language].locale, keyboards[kbd].xkb, keyboards[kbd].console, encrypt, keyboards[kbd].installer, user);
	for (const char *c = p1; *c; c++) {
		if (*c == '\'')
			fputs("'\\''", f);
		else
			fputc(*c, f);
	}
	fputs("'\n", f);
	fclose(f);
	memset(p1, 0, sizeof(p1));

	pid_t pid = fork();
	if (!pid) {
		int n = open("/tmp/install.log", O_WRONLY | O_CREAT | O_APPEND, 0600);
		dup2(n, 1); dup2(n, 2);
		execl("/bin/sh", "sh", "/install.sh", NULL);
		_exit(127);
	}
	int st = 0, done = 0;
	while (!done) {
		char step[120] = "Starting";
		int percent = 0;
		f = fopen("/tmp/step", "r");
		if (f) {
			if (!fgets(step, sizeof(step), f))
				step[0] = 0;
			fclose(f);
			step[strcspn(step, "\n")] = 0;
		}
		f = fopen("/tmp/percent", "r");
		if (f) {
			if (fscanf(f, "%d", &percent) != 1)
				percent = 0;
			fclose(f);
		}
		header("Installing");
		text(100, 220, step, FG);
		progress_bar(340, percent);
		text(100, 470, "You can leave the tablet alone. Keep it charged if you can.", 0xa8b8c4);
		present();
		for (int i = 0; i < 15; i++) {
			flush_frame();
			usleep(33000);
		}
		if (waitpid(pid, &st, WNOHANG) == pid)
			done = 1;
	}
	if (WIFEXITED(st) && !WEXITSTATUS(st)) {
		ask("Done. The tablet will start Arch after you reboot.", "The first start copies firmware and takes longer.", NULL, "Reboot", NULL, ACC);
	} else {
		char step[120] = "Install failed";
		f = fopen("/tmp/step", "r");
		if (f) {
			if (!fgets(step, sizeof(step), f))
				step[0] = 0;
			fclose(f);
			step[strcspn(step, "\n")] = 0;
		}
		ask(step, "Log: /tmp/install.log in the USB shell.", "Rebooting returns to this installer.", "Reboot", NULL, WARN);
	}
	sync();
	run((char *const *)REBOOT);
	return 0;
}

/* Open the encrypted data as /dev/mapper/userdata. 0 when open, 1 if skipped (rescue only) */
static int unlock(const char *dev, int can_skip)
{
	static char pw[128], dump[4096];
	char *dumpcmd[] = { "cryptsetup", "luksDump", (char *)dev, NULL };
	char *open_cmd[] = { "cryptsetup", "open", "--allow-discards", "--key-file", "-", (char *)dev, "userdata", NULL };

	setenv("DM_DISABLE_UDEV", "1", 1);
	open_fb();
	open_touch();
	/* The installer stored the keyboard layout in the header, it is not secret */
	if (capture(dumpcmd, dump, sizeof(dump)) > 0) {
		const char *k = strstr(dump, "kbd=");
		for (int i = 0; k && i < (int)(sizeof(kbd_layouts) / sizeof(kbd_layouts[0])); i++)
			if (!strncmp(k + 4, kbd_layouts[i].id, strlen(kbd_layouts[i].id)))
				kbd_layout = i;
	}
	const char *title = "Enter your password to start";
	for (;;) {
		if (!keyboard(title, "Unlock", 0, pw, sizeof(pw))) {
			if (can_skip)
				return 1;
			continue;
		}
		header("Unlocking...");
		present();
		int fd[2];
		if (pipe(fd))
			return 2;
		pid_t p = fork();
		if (!p) {
			int n = open("/dev/null", O_RDWR);
			dup2(fd[0], 0); dup2(n, 1); dup2(n, 2);
			close(fd[0]); close(fd[1]);
			execvp(open_cmd[0], open_cmd);
			_exit(127);
		}
		close(fd[0]);
		if (write(fd[1], pw, strlen(pw)) < 0)
			title = "Could not pass the password, try again";
		close(fd[1]);
		memset(pw, 0, sizeof(pw));
		int st = 0;
		waitpid(p, &st, 0);
		if (WIFEXITED(st) && !WEXITSTATUS(st)) {
			rect(0, 0, fbw, fbh, 0);
			present();
			close_screen();
			return 0;
		}
		title = "Wrong password, try again";
	}
}

/* Snapshots as "number|date|type|description", newest first */
#define MAXSNAP 10
static int rescue_list(char lines[MAXSNAP][120])
{
	static char out[8192];
	char *cmd[] = { "sh", "/rescue.sh", "list", NULL };
	int n = 0;

	capture(cmd, out, sizeof(out));
	for (char *l = strtok(out, "\n"); l && n < MAXSNAP; l = strtok(NULL, "\n"))
		snprintf(lines[n++], 120, "%s", l);
	return n;
}

static void rescue_result(char *const cmd[], const char *ok)
{
	header("Working...");
	present();
	if (!run(cmd))
		ask(ok, "Reboot to start it.", NULL, "Reboot", NULL, ACC);
	else
		ask("That did not work.", "Nothing was changed if it failed early.", "Details: /tmp/rescue.log in the USB shell.", "Reboot", NULL, WARN);
	sync();
	run((char *const *)REBOOT);
}

/* Vol Up at power on with a system on btrfs: roll back, or go on to the installer */
static void rescue(void)
{
	static char snaps[MAXSNAP][120];
	char kind[16] = "";
	FILE *f = fopen("/tmp/rescue", "r");
	if (!f)
		return;
	if (!fgets(kind, sizeof(kind), f))
		kind[0] = 0;
	fclose(f);
	const int btrfs = !strncmp(kind, "btrfs", 5);
	const struct btn bsnap = { 100, 220, fbw - 200, 160 }, bundo = { 100, 410, fbw - 200, 160 };
	const struct btn binst = { 100, 600, fbw - 200, 160 }, bboot = { 100, 790, fbw - 200, 160 };

	for (;;) {
		header("Rescue");
		if (btrfs) {
			button(&bsnap, "Go back to a snapshot", ACC);
			button(&bundo, "Undo the last go-back", BTN);
		} else {
			text(100, 260, "Data is locked or not btrfs: snapshots are not available.", FG);
		}
		button(&binst, "Install again (erases everything)", WARN);
		button(&bboot, "Reboot", BTN);
		text(100, fbh - 120, "USB shell: serial gadget, boot logs in /s1/mnt/r/@/var/lib/gts7xl/early", 0xa8b8c4);
		int x, y;
		wait_tap(&x, &y, 0);
		if (hit(&bboot, x, y)) {
			sync();
			run((char *const *)REBOOT);
		}
		if (hit(&binst, x, y)) {
			char *close_cmd[] = { "sh", "/rescue.sh", "close", NULL };
			run(close_cmd);
			return;
		}
		if (btrfs && hit(&bundo, x, y) &&
		    ask("Return to the system as it was before the last go-back?", "Home folders are not touched.", NULL, "Undo", "Back", ACC)) {
			char *cmd[] = { "sh", "/rescue.sh", "undo", NULL };
			rescue_result(cmd, "The system is back as it was.");
		}
		if (!btrfs || !hit(&bsnap, x, y))
			continue;
		int n = rescue_list(snaps);
		struct btn b[MAXSNAP];
		const struct btn bback = { 100, fbh - 200, 500, 150 };
		header("Choose a snapshot");
		if (!n)
			text(100, 220, "No snapshots yet.", FG);
		for (int i = 0; i < n; i++) {
			char l[120], *num = strtok(snaps[i], "|"), *date = strtok(NULL, "|"), *type = strtok(NULL, "|"), *desc = strtok(NULL, "|");
			snprintf(l, sizeof(l), "%4s  %.19s  %-6.6s %.50s", num ? num : "", date ? date : "", type ? type : "", desc ? desc : "");
			b[i] = (struct btn){ 100, 170 + i * 120, fbw - 200, 105 };
			button(&b[i], l, BTN);
		}
		button(&bback, "Back", BTN);
		for (int done = 0; !done;) {
			wait_tap(&x, &y, 0);
			if (hit(&bback, x, y))
				break;
			for (int i = 0; i < n; i++) {
				if (!hit(&b[i], x, y))
					continue;
				char line[80];
				snprintf(line, sizeof(line), "Snapshot %s. Home folders are not touched.", snaps[i]);
				if (ask("Go back to this snapshot?", line, "The current system is kept, Undo returns to it.", "Go back", "Back", ACC)) {
					char *cmd[] = { "sh", "/rescue.sh", "rollback", snaps[i], NULL };
					rescue_result(cmd, "Done: the system is back at that snapshot.");
				}
				done = 1;
				break;
			}
		}
	}
}

/* Join a network from the list, remember it, then fetch the installer */
static void join(int i, const char *pw)
{
	struct saved *w = saved_find(nets[i].ssid);

	rect(0, 0, fbw, fbh, BG);
	text(100, 160, "Connecting...", FG);
	present();
	int r = wifi_connect(&nets[i], pw);
	if (r == -2 && w && !strcmp(w->pw, pw)) {
		w->bad = 1;
		snprintf(status, sizeof(status), "Saved password for %.40s failed. Tap it to enter it again", nets[i].ssid);
	} else if (r == -2) {
		snprintf(status, sizeof(status), "Could not join. Wrong password?");
	} else if (r == -3) {
		snprintf(status, sizeof(status), "Joined, but got no address");
	} else if (r) {
		snprintf(status, sizeof(status), "Connection failed (%d)", r);
	} else {
		saved_put(nets[i].ssid, pw);
		fetch_installer();
	}
}

/*
 * Charger mode: the bootloader started us because a charger was plugged into the
 * powered-off tablet (androidboot.mode=charger). Show the charge, keep the
 * thermal limits of gts7xl-charge-control, power off when the charger goes away,
 * start the system when power is held.
 */
#define PS "/sys/class/power_supply/"
#define BAT PS "max170xx_battery/"
#define CHG PS "max77705-charger/"
#define USBC PS "max77705-usbc/"
#define DCHG PS "pca9468-charger/"

static long read_long(const char *path, long def)
{
	char b[32];
	FILE *f = fopen(path, "r");
	long v = def;

	if (f) {
		if (fgets(b, sizeof(b), f))
			v = strtol(b, NULL, 10);
		fclose(f);
	}
	return v;
}

static void read_str(const char *path, char *out, int max)
{
	FILE *f = fopen(path, "r");

	out[0] = 0;
	if (f) {
		if (fgets(out, max, f))
			out[strcspn(out, "\n")] = 0;
		fclose(f);
	}
}

static void write_long(const char *path, long v)
{
	FILE *f = fopen(path, "w");

	if (f) {
		fprintf(f, "%ld", v);
		fclose(f);
	}
}

/* Temperature of a thermal zone by type, in C; -100 when it is missing */
static double zone_temp(const char *type)
{
	for (int i = 0; i < 64; i++) {
		char p[64], t[32];
		snprintf(p, sizeof(p), "/sys/class/thermal/thermal_zone%d/type", i);
		read_str(p, t, sizeof(t));
		if (!t[0])
			continue;
		if (!strcmp(t, type)) {
			snprintf(p, sizeof(p), "/sys/class/thermal/thermal_zone%d/temp", i);
			long v = read_long(p, -100000);
			return v / 1000.0;
		}
	}
	return -100;
}

static void text_big(int x, int y, const char *s, unsigned c, int sc)
{
	for (; *s; s++, x += 8 * sc) {
		const unsigned char *g = font_8x16 + (unsigned char)*s * 16;
		for (int r = 0; r < 16; r++)
			for (int b = 0; b < 8; b++)
				if (g[r] & (0x80 >> b))
					rect(x + b * sc, y + r * sc, sc, sc, c);
	}
}

static void text_center(int y, const char *s, unsigned c, int sc)
{
	text_big((fbw - (int)strlen(s) * 8 * sc) / 2, y, s, c, sc);
}

static int screen_lit = 1;

static void screen(int on)
{
	struct drm_mode_crtc c = { .crtc_id = crtc_on.crtc_id };

	if (on == screen_lit)
		return;
	if (on) {
		c = crtc_on;
		c.set_connectors_ptr = (unsigned long)&crtc_conn;
	}
	if (!ioctl(drm_fd, DRM_IOCTL_MODE_SETCRTC, &c))
		screen_lit = on;
}

static int pwr_fd[4], npwr;

static void open_power_keys(void)
{
	for (int i = 0; i < 32 && npwr < 4; i++) {
		char p[40];
		unsigned char bits[KEY_MAX / 8 + 1] = { 0 };
		snprintf(p, sizeof(p), "/dev/input/event%d", i);
		int fd = open(p, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) >= 0 &&
		    (bits[KEY_POWER / 8] & (1 << (KEY_POWER % 8))))
			pwr_fd[npwr++] = fd;
		else
			close(fd);
	}
}

static double now_s(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

/* Thermal limits as in gts7xl-charge-control (Samsung's sec-battery values) */
static int thermal_stopped;

static int ramp(double t, double full_at, double floor_at, int full)
{
	if (t <= full_at)
		return full;
	if (t >= floor_at)
		return 500;
	return full - (int)((full - 500) * (t - full_at) / (floor_at - full_at));
}

static int charge_limit(double b, double c, int full)
{
	if (b < -50 || c < -50)
		return 500;
	if (thermal_stopped) {
		if (b <= 48 && c <= 77 && b >= 2)
			thermal_stopped = 0;
	} else if (b >= 50 || c >= 80 || b < 0) {
		thermal_stopped = 1;
	}
	if (thermal_stopped)
		return 0;
	int lim = ramp(b, 38, 45, full), l2 = ramp(c, 60, 75, full);
	if (l2 < lim)
		lim = l2;
	if (b < 15 && lim > 1000)
		lim = 1000;
	return lim;
}

static void kmsg(const char *m)
{
	FILE *f = fopen("/dev/kmsg", "w");

	if (f) {
		fprintf(f, "gts7xl-charger: %s\n", m);
		fclose(f);
	}
}

/* TrueType text for the charging screen; the bitmap font stands in without it */
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "stb_truetype.h"

static stbtt_fontinfo ttf;
static int ttf_ok = -1;

static int ttf_load(void)
{
	static const char *const paths[] = { "/usr/share/fonts/dejavu/DejaVuSans.ttf",
					     "/s1/usr/share/fonts/dejavu/DejaVuSans.ttf",
					     "/usr/share/fonts/TTF/DejaVuSans.ttf" };
	if (ttf_ok >= 0)
		return ttf_ok;
	ttf_ok = 0;
	for (unsigned i = 0; i < sizeof(paths) / sizeof(*paths) && !ttf_ok; i++) {
		FILE *f = fopen(paths[i], "rb");
		if (!f)
			continue;
		fseek(f, 0, SEEK_END);
		long n = ftell(f);
		fseek(f, 0, SEEK_SET);
		unsigned char *d = malloc(n);
		if (d && fread(d, 1, n, f) == (size_t)n && stbtt_InitFont(&ttf, d, 0))
			ttf_ok = 1;
		fclose(f);
	}
	return ttf_ok;
}

static void blend(int x, int y, unsigned c, int a)
{
	if (x < 0 || y < 0 || x >= fbw || y >= fbh || a <= 0)
		return;
	unsigned *p = (unsigned *)(fb + y * stride) + x;
	if (a >= 255) {
		*p = c;
		return;
	}
	unsigned o = *p, r = 0;
	for (int sh = 0; sh < 24; sh += 8)
		r |= ((((o >> sh) & 255) * (255 - a) + ((c >> sh) & 255) * a) / 255) << sh;
	*p = r;
}

/* Width of s at pixel height px */
static int ttf_width(const char *s, float px)
{
	float sc = stbtt_ScaleForPixelHeight(&ttf, px), w = 0;
	for (; *s; s++) {
		int adv, lsb;
		stbtt_GetCodepointHMetrics(&ttf, (unsigned char)*s, &adv, &lsb);
		w += adv * sc;
		if (s[1])
			w += stbtt_GetCodepointKernAdvance(&ttf, (unsigned char)s[0], (unsigned char)s[1]) * sc;
	}
	return (int)w;
}

/* Draw s with its baseline at y; returns the x after the last glyph */
static int ttf_text(int x, int y, const char *s, float px, unsigned c)
{
	float sc = stbtt_ScaleForPixelHeight(&ttf, px), fx = x;
	for (; *s; s++) {
		int adv, lsb, w = 0, h = 0, xo = 0, yo = 0;
		stbtt_GetCodepointHMetrics(&ttf, (unsigned char)*s, &adv, &lsb);
		unsigned char *bm = stbtt_GetCodepointBitmapSubpixel(&ttf, sc, sc, fx - (int)fx, 0, (unsigned char)*s, &w, &h, &xo, &yo);
		for (int j = 0; bm && j < h; j++)
			for (int i = 0; i < w; i++)
				blend((int)fx + xo + i, y + yo + j, c, bm[j * w + i]);
		stbtt_FreeBitmap(bm, NULL);
		fx += adv * sc;
		if (s[1])
			fx += stbtt_GetCodepointKernAdvance(&ttf, (unsigned char)s[0], (unsigned char)s[1]) * sc;
	}
	return (int)fx;
}

static void ttf_center(int y, const char *s, float px, unsigned c)
{
	ttf_text((fbw - ttf_width(s, px)) / 2, y, s, px, c);
}

/*
 * The stock charging ring (/system/media/charging_vi_level*.spi, measured from
 * the frames): a gradient arc in the speed colour with a round head, fading over
 * 330 degrees into the grey track, turning clockwise. Same place and size as the
 * bootloader's charging icon (r 144..176 at 2800x1752), so the screens join up.
 */
static const unsigned char ring_fade[24] = {	/* 15 degree steps behind the head, /255 */
	255, 252, 250, 250, 245, 242, 240, 227, 224, 214, 196, 186,
	173, 163, 140, 117, 99, 69, 43, 33, 18, 13, 0, 0 };
#define TRACK_GREY 0x6c6c6c

static unsigned mix(unsigned a, unsigned b, int t)	/* t/255 of b over a */
{
	unsigned r = 0;
	for (int sh = 0; sh < 24; sh += 8)
		r |= ((((a >> sh) & 255) * (255 - t) + ((b >> sh) & 255) * t) / 255) << sh;
	return r;
}

static void spin_ring(int cx, int cy, float ri, float ro, float head, unsigned col)
{
	const float pi2 = 2 * 3.14159265f, mid = (ri + ro) / 2, half = (ro - ri) / 2;
	float hx = cx + mid * __builtin_sinf(head), hy = cy - mid * __builtin_cosf(head);
	int ext = (int)ro + 2;

	for (int y = cy - ext; y <= cy + ext; y++)
		for (int x = cx - ext; x <= cx + ext; x++) {
			float dx = x - cx + 0.5f, dy = y - cy + 0.5f;
			float d = __builtin_sqrtf(dx * dx + dy * dy);
			float cov = half - __builtin_fabsf(d - mid) + 0.5f;
			/* Round head: a disc at the end of the coloured arc */
			float ex = x + 0.5f - hx, ey = y + 0.5f - hy;
			float cap = half - __builtin_sqrtf(ex * ex + ey * ey) + 0.5f;
			if (cov <= 0 && cap <= 0)
				continue;
			float ang = __builtin_atan2f(dx, -dy);
			float behind = head - ang;	/* how far behind the head, 0..2pi */
			while (behind < 0)
				behind += pi2;
			while (behind >= pi2)
				behind -= pi2;
			float f = behind / pi2 * 24;
			int i = (int)f, t = i >= 23 ? 0 : ring_fade[i] + (int)((ring_fade[i + 1] - ring_fade[i]) * (f - i));
			unsigned c = mix(TRACK_GREY, col, t);
			float a = cov;
			if (cap > a) {
				a = cap;
				c = col;
			}
			blend(x, y, c, a >= 1 ? 255 : (int)(a * 255));
		}
}

/* Lightning bolt, as on the stock fast-charging screen: a polygon, 4x4 supersampled */
static void bolt(int cx, int cy, int h, unsigned c)
{
	static const float px[] = { 0.62f, 0.10f, 0.44f, 0.32f, 0.88f, 0.54f };
	static const float py[] = { 0.00f, 0.58f, 0.58f, 1.00f, 0.40f, 0.40f };
	int w = h * 0.9f, x0 = cx - w / 2, y0 = cy - h / 2;
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			int hits = 0;
			for (int sy = 0; sy < 4; sy++)
				for (int sx = 0; sx < 4; sx++) {
					float fx = (x + (sx + 0.5f) / 4) / h, fy = (y + (sy + 0.5f) / 4) / h;
					int in = 0;
					for (int i = 0, j = 5; i < 6; j = i++)
						if ((py[i] > fy) != (py[j] > fy) &&
						    fx < (px[j] - px[i]) * (fy - py[i]) / (py[j] - py[i]) + px[i])
							in = !in;
					hits += in;
				}
			blend(x0 + x, y0 + y, c, hits * 255 / 16);
		}
}

#ifndef CHARGER_GRID
#define CHARGER_GRID 0
#endif
#define GREY 0x9a9a9a
/* Speed colours of the stock levels 1-3: normal, fast (9 V PD), super fast (PPS) */
static const unsigned speed_col[3] = { 0x4acc60, 0x0ccca7, 0x0bafcb };

static int ring_cx, ring_cy, ring_ri, ring_ro, ring_mode;


/* Head angle of the turning ring at time t: one turn every 1.4 s */
static float ring_head(double t)
{
	return (float)(t / 1.4 - (long)(t / 1.4)) * 2 * 3.14159265f;
}

/* One animation step: only the ring's box is redrawn and sent */
static void charger_frame(double t)
{
	int x0 = ring_cx - ring_ro - 2, y0 = ring_cy - ring_ro - 2, n = 2 * ring_ro + 5;
	float head = ring_head(t);

	/* Clear the ring band only, the number inside stays */
	for (int y = y0; y < y0 + n; y++)
		for (int x = x0; x < x0 + n; x++) {
			float dx = x - ring_cx + 0.5f, dy = y - ring_cy + 0.5f, d = __builtin_sqrtf(dx * dx + dy * dy);
			if (d > ring_ri - 3 && x >= 0 && y >= 0 && x < fbw && y < fbh)
				((unsigned *)(fb + y * stride))[x] = 0;
		}
	spin_ring(ring_cx, ring_cy, ring_ri, ring_ro, head, speed_col[ring_mode]);
	for (int y = y0 < 0 ? 0 : y0; y < y0 + n && y < fbh; y++)
		memcpy(scanout + y * stride + x0 * 4, fb + y * stride + x0 * 4, n * 4);
	flush_frame();
}

/* mode: 0 normal, 1 fast (9 V PD), 2 super fast (PPS direct charging) */
static void draw_charger(int pct, const char *status, long ma, long mv, double bt, int mode, const char *note)
{
	char l[96];
	int full = !strcmp(status, "Full") || pct >= 100;

	rect(0, 0, fbw, fbh, 0);
	if (!ttf_load()) {
		/* No font: the plain screen */
		snprintf(l, sizeof(l), pct < 0 ? "--%%" : "%d%%", pct);
		text_center(fbh / 2 - 300, l, FG, 14);
		snprintf(l, sizeof(l), "%s %.2f A  %.2f V  %.0f C", full ? "Charged" : "Charging", ma / 1000.0, mv / 1000.0, bt);
		text_center(fbh / 2, l, 0xc0c0c0, 4);
		text_center(fbh - 200, note ? note : "Hold the power key to start", 0x808080, 3);
		goto done;
	}
	/* The bootloader's icon geometry, scaled from its 2800 px wide layout */
	float sc = (fbw > fbh ? fbw : fbh) / 2800.0f;
	int cx = fbw / 2, cy = fbh / 2;
	ring_cx = cx; ring_cy = cy; ring_ri = (int)(144 * sc); ring_ro = (int)(176 * sc);
	ring_mode = mode > 2 ? 2 : mode < 0 ? 0 : mode;
	/* Where the animation is now, so the full redraw does not make it jump */
	spin_ring(cx, cy, ring_ri, ring_ro, ring_head(now_s()), speed_col[ring_mode]);

	/* Percentage in the ring, the sign smaller like the stock digits */
	char num[8];
	snprintf(num, sizeof(num), pct < 0 ? "--" : "%d", pct);
	float big = 120 * sc, small = 54 * sc;
	int wn = ttf_width(num, big), wp = ttf_width("%", small), x = cx - (wn + wp) / 2, base = cy + (int)(big * 0.36f);
	x = ttf_text(x, base, num, big, FG);
	ttf_text(x + 4, base, "%", small, FG);

	int y = cy + ring_ro + (int)(110 * sc);
	if (mv <= 0)
		snprintf(l, sizeof(l), "Reading the battery...");
	else if (full)
		snprintf(l, sizeof(l), "Fully charged");
	else if (ma > 0)
		snprintf(l, sizeof(l), "%s", mode == 2 ? "Super fast charging" : mode ? "Fast charging" : "Charging");
	else
		snprintf(l, sizeof(l), "%s", status[0] ? status : "Not charging");
	float tp = 52 * sc;
	if (mode && !full && ma > 0) {
		int w = ttf_width(l, tp);
		bolt((fbw - w) / 2 - (int)(tp * 0.75f), y - (int)(tp * 0.36f), (int)tp, speed_col[ring_mode]);
		ttf_text((fbw - w) / 2 + (int)(tp * 0.15f), y, l, tp, FG);
	} else {
		ttf_center(y, l, tp, FG);
	}
	if (mv > 0) {
		snprintf(l, sizeof(l), "%.2f A   %.2f V   %.0f\xb0" "C", ma / 1000.0, mv / 1000.0, bt);
		ttf_center(y + (int)(80 * sc), l, 38 * sc, GREY);
	}
	ttf_center(fbh - (int)(90 * sc), note ? note : "Hold the power key to start", 36 * sc, 0x707070);
	if (getenv("S1UI_GRID") || !access("/s1/grid", F_OK) || CHARGER_GRID) {
		/* Measuring aid: grid in panel pixels, labelled every 500 */
		for (int gx = 0; gx < fbw; gx += 100)
			for (int gy = 0; gy < fbh; gy++)
				blend(gx, gy, gx % 500 ? 0x303030 : 0x806000, 255);
		for (int gy = 0; gy < fbh; gy += 100)
			for (int gx = 0; gx < fbw; gx++)
				blend(gx, gy, gy % 500 ? 0x303030 : 0x806000, 255);
		for (int g = 0; g < fbw || g < fbh; g += 500) {
			char t[16];
			snprintf(t, sizeof(t), "%d", g);
			if (g < fbw)
				ttf_text(g + 6, 40, t, 32, 0xc09000);
			if (g < fbh && g)
				ttf_text(6, g - 8, t, 32, 0xc09000);
		}
		rect(cx - 60, cy, 121, 3, 0xff4040);
		rect(cx, cy - 60, 3, 121, 0xff4040);
		snprintf(l, sizeof(l), "%dx%d  centre %d,%d  r %d..%d", fbw, fbh, cx, cy, ring_ri, ring_ro);
		ttf_text(20, fbh - 40, l, 36, 0xc09000);
	}
done:
	present();
	/* Test aid: S1UI_DUMP=<file> saves each frame as raw XRGB */
	const char *dump = getenv("S1UI_DUMP");
	FILE *f = dump ? fopen(dump, "w") : NULL;
	if (f) {
		fprintf(f, "%d %d %d\n", fbw, fbh, stride);
		fwrite(fb, 1, fb_size, f);
		fclose(f);
	}
}

static int charger(void)
{
	char status[32];
	int offline = 0, cur = -1, pressed = 0;
	double lit_until, press_at = 0, last_log = 0;

	open_fb();
	open_power_keys();
	kmsg("started");
	lit_until = now_s() + 15;
	for (;;) {
		int pct = read_long(BAT "capacity", -1);
		long ma = read_long(BAT "current_now", 0) / 1000, mv = read_long(BAT "voltage_now", 0) / 1000;
		int online = read_long(USBC "online", 0) == 1 || read_long(CHG "online", 0) == 1;
		int dc = read_long(DCHG "online", 0) == 1;
		long vin = read_long(USBC "voltage_now", 5000000) / 1000;
		double bt = zone_temp("batt-thermal"), ct = zone_temp("chg-thermal");
		int mode = dc ? 2 : vin >= 9000;
		read_str(CHG "status", status, sizeof(status));

		/* Charge current: down at once, up in steps (the charger has no off switch) */
		int want = charge_limit(bt, ct, vin >= 9000 ? 2650 : 900);
		int next = cur < 0 || want < cur ? want : (want < cur + 100 ? want : cur + 100);
		if (online && next != cur) {
			write_long(CHG "constant_charge_current", (next < 100 ? 100 : next) * 1000L);
			cur = next;
		}
		if (now_s() - last_log > 60) {
			char m[160];
			snprintf(m, sizeof(m), "%d%% %s %ld mA %ld mV batt %.1f C chg %.1f C in %ld mV cc %d dc %d",
				 pct, status, ma, mv, bt, ct, vin, cur, dc);
			kmsg(m);
			last_log = now_s();
		}

		/* Charger gone for 3 s: nothing left to do here */
		offline = online ? 0 : offline + 1;
		if (offline >= 3) {
			kmsg("charger removed, powering off");
			screen(1);
			draw_charger(pct, status, ma, mv, bt, mode, "Charger removed, powering off");
			sleep(2);
			sync();
			reboot(RB_POWER_OFF);
		}

		if (now_s() < lit_until) {
			screen(1);
			draw_charger(pct, status, ma, mv, bt, mode, thermal_stopped ? "Too hot, charging paused" : NULL);
		} else {
			screen(0);
		}

		/* Power key: a press lights the screen, holding it 1.5 s starts the system */
		struct pollfd pf[4];
		for (int i = 0; i < npwr; i++)
			pf[i] = (struct pollfd){ .fd = pwr_fd[i], .events = POLLIN };
		double until = now_s() + 1;
		while (now_s() < until) {
			int left = (int)((until - now_s()) * 1000) + 1;
			if (pressed)
				left = left > 100 ? 100 : left;
			/* The ring turns while the screen is on */
			if (screen_lit && left > 33)
				left = 33;
			poll(pf, npwr, left);
			if (screen_lit && now_s() < lit_until)
				charger_frame(now_s());
			for (int i = 0; i < npwr; i++) {
				struct input_event ev;
				while (read(pwr_fd[i], &ev, sizeof(ev)) == sizeof(ev)) {
					if (ev.type != EV_KEY || ev.code != KEY_POWER)
						continue;
					if (ev.value == 1) {
						pressed = 1;
						press_at = now_s();
						lit_until = now_s() + 15;
					} else if (ev.value == 0) {
						pressed = 0;
					}
				}
			}
			if (pressed && now_s() - press_at >= 1.5) {
				kmsg("power held, starting the system");
				screen(1);
				draw_charger(pct, status, ma, mv, bt, mode, "Starting...");
				sync();
				reboot(RB_AUTOBOOT);
			}
			if (pressed && !screen_lit)
				break;
		}
	}
}

int main(int argc, char **argv)
{
	/*
	 * Started in the background without stdio. The display and touch fds are
	 * close-on-exec, so children would then run with 0-2 closed, and busybox
	 * wget's TLS helper mixes up its socket and reads ciphertext as headers
	 * ("bad header line"). Keep 0-2 on /dev/null.
	 */
	for (int n; (n = open("/dev/null", O_RDWR)) >= 0;)
		if (n > 2) {
			close(n);
			break;
		}
	setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1);
	if (argc > 1 && !strcmp(argv[1], "--stage2"))
		return stage2();
	if (argc > 1 && !strcmp(argv[1], "--charger"))
		return charger();
	if (argc > 4 && !strcmp(argv[1], "--charger-preview")) {
		/* Development aid: draw one frame off screen (see S1UI_DUMP) */
		fbw = 2800; fbh = 1752; stride = fbw * 4; fb_size = stride * fbh;
		fb = malloc(fb_size); scanout = malloc(fb_size);
		draw_charger(atoi(argv[2]), "Charging", atol(argv[3]), 4012, 27.4, atoi(argv[4]), NULL);
		return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "--volup"))
		return volup_held() ? 0 : 1;
	if (argc > 2 && !strcmp(argv[1], "--unlock"))
		return unlock(argv[2], argc > 3);
	static char pw[64];
	static char *rb[] = { "reboot", "-f", NULL };

	open_fb();
	const struct btn bscan = { 100, fbh - 200, 500, 150 }, breboot = { fbw - 600, fbh - 200, 500, 150 };
	open_touch();
	rect(0, 0, fbw, fbh, BG);
	text(100, 60, "Galaxy Tab S7+ Linux installer", FG);
	if (touch_fd < 0) {
		text(100, 160, "No touchscreen found", WARN);
		present();
		sleep(600);
		return 2;
	}
	rescue();
	rect(0, 0, fbw, fbh, BG);
	text(100, 60, "Galaxy Tab S7+ Linux installer", FG);
	text(100, 160, "Starting Wi-Fi...", FG);
	present();
	wifi_start();
	saved_load();
	snprintf(status, sizeof(status), "Choose a network");
	for (int need_scan = 1, first = 1;;) {
		if (need_scan) {
			rect(100, 150, fbw - 200, 70, BG);
			text(100, 160, "Scanning...", FG);
			present();
			wifi_scan();
			need_scan = 0;
		}
		/* Once per start: join the first saved network in range unless tapped */
		for (int i = 0; first && i < nnets; i++) {
			struct saved *w = saved_find(nets[i].ssid);
			if (!w || w->bad)
				continue;
			first = 0;
			int x, y, tapped = 0;
			for (int left = 5; left > 0 && !tapped; left--) {
				char l[120];
				rect(0, 0, fbw, fbh, BG);
				text(100, 60, "Galaxy Tab S7+ Linux installer", FG);
				snprintf(l, sizeof(l), "Connecting to %.60s in %d", w->ssid, left);
				text(100, 220, l, FG);
				text(100, 300, "Tap anywhere to choose another network", FG);
				tapped = wait_tap(&x, &y, 1000);
			}
			if (!tapped) {
				snprintf(pw, sizeof(pw), "%s", w->pw);
				join(i, pw);
				memset(pw, 0, sizeof(pw));
			}
			break;
		}
		first = 0;
		rect(0, 0, fbw, fbh, BG);
		text(100, 60, "Galaxy Tab S7+ Linux installer", FG);
		text(100, 160, status, FG);
		struct btn rows_b[MAXNET];
		for (int i = 0; i < nnets; i++) {
			char l[100];
			rows_b[i] = (struct btn){ 100, 260 + i * 140, fbw - 200, 125 };
			struct saved *w = saved_find(nets[i].ssid);
			snprintf(l, sizeof(l), "%-40.40s %4d dBm%s%s", nets[i].ssid, nets[i].level,
				 nets[i].open ? "  open" : "", w && !w->bad ? "  saved" : "");
			button(&rows_b[i], l, BTN);
		}
		if (!nnets)
			text(100, 300, "No networks found", FG);
		button(&bscan, "Scan again", ACC);
		button(&breboot, "Reboot", WARN);

		int x, y;
		wait_tap(&x, &y, 0);
		if (hit(&breboot, x, y)) {
			sync();
			run(rb);
		}
		if (hit(&bscan, x, y)) {
			need_scan = 1;
			continue;
		}
		for (int i = 0; i < nnets; i++) {
			if (!hit(&rows_b[i], x, y))
				continue;
			char title[100];
			struct saved *w = saved_find(nets[i].ssid);
			pw[0] = 0;
			snprintf(title, sizeof(title), "Password: %.60s", nets[i].ssid);
			if (w && !w->bad)
				snprintf(pw, sizeof(pw), "%s", w->pw);
			else if (!nets[i].open && !keyboard(title, "Connect", 0, pw, sizeof(pw)))
				break;
			join(i, pw);
			memset(pw, 0, sizeof(pw));
			break;
		}
	}
}
