// SPDX-License-Identifier: BSD-3-Clause
/*
 * gts7xl-fplegacy: the QSEECom calls of Samsung's fingerprint stack, served over
 * a Unix socket on top of the legacy QSEECOM path (/dev/gts7xl-qsee), the way
 * Android's own qseecom driver loads and drives the TA.
 *
 * Same wire format as fpqsee.c, so the bionic libQSEEComAPI shim
 * (qseecom-shim.c) works with either daemon:
 *   request  u32 op, u32 handle, u32 a, u32 b, then payload
 *   reply    i32 status, u32 handle, u32 len, then payload
 * op 1 start:    a = shared buffer size, payload = TA name
 * op 2 send:     a = request length, b = response length, payload = request
 *                reply payload = response, then the request area as the TA left it
 * op 3 shutdown
 * op 4 bandwidth (accepted, no-op)
 * op 5 send with the response area: payload = request, then the response buffer
 *
 * The kernel module must be loaded with region=1: TrustZone takes the 18 MB
 * securefp image and its 2 MB commands only from a pre-bridged region.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

struct gts7xl_qsee_lookup {
	char name[64];
	uint32_t app_id;
};

struct gts7xl_qsee_send {
	uint32_t app_id, req_len, rsp_len, pad;
	uint64_t req, rsp;
};

struct gts7xl_qsee_load {
	uint64_t image;
	uint32_t mdt_len, img_len, library, app_id;
};

#define GTS7XL_QSEE_LOOKUP	_IOWR('Q', 1, struct gts7xl_qsee_lookup)
#define GTS7XL_QSEE_SEND	_IOWR('Q', 2, struct gts7xl_qsee_send)
#define GTS7XL_QSEE_LOAD	_IOWR('Q', 3, struct gts7xl_qsee_load)

#define MAX_APPS	8
#define MAX_BUF		(8U << 20)
#define OP_START	1
#define OP_SEND		2
#define OP_SHUTDOWN	3
#define OP_BANDWIDTH	4
#define OP_SEND_RSP	5	/* as send, payload = request then the response area */

static const char *image_dir = "/vendor/firmware_mnt/image";
static int qsee = -1;
/* The HAL keeps one connection per TA open (securefp, then authhat): one thread each */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
	uint32_t id;
	char name[64];
} apps[MAX_APPS];

static int read_all(int fd, void *buf, size_t len)
{
	char *p = buf;

	while (len) {
		ssize_t n = read(fd, p, len);
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

static int write_all(int fd, const void *buf, size_t len)
{
	const char *p = buf;

	while (len) {
		ssize_t n = write(fd, p, len);
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

/* name.mdt followed by name.b00, .b01, ... back to back, as qseecom loads it */
static unsigned char *read_image(const char *name, uint32_t *mdt_len, uint32_t *len)
{
	unsigned char *img = NULL;
	size_t total = 0;

	for (int i = -1; i < 100; i++) {
		char path[512];
		struct stat st;
		unsigned char *n;
		int fd;

		if (i < 0)
			snprintf(path, sizeof(path), "%s/%s.mdt", image_dir, name);
		else
			snprintf(path, sizeof(path), "%s/%s.b%02d", image_dir, name, i);
		fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			if (i < 0)
				return NULL;
			break;
		}
		if (fstat(fd, &st) || !(n = realloc(img, total + st.st_size)) ||
		    read_all(fd, n + total, st.st_size)) {
			close(fd);
			free(img);
			return NULL;
		}
		close(fd);
		img = n;
		if (i < 0)
			*mdt_len = st.st_size;
		total += st.st_size;
	}
	*len = total;
	return img;
}

static int start_app(const char *name)
{
	struct gts7xl_qsee_lookup lk = { 0 };
	struct gts7xl_qsee_load ld = { 0 };
	unsigned char *img;
	int slot;

	for (slot = 0; slot < MAX_APPS; slot++)
		if (apps[slot].id && !strcmp(apps[slot].name, name))
			return slot + 1;
	for (slot = 0; slot < MAX_APPS && apps[slot].id; slot++)
		;
	if (slot == MAX_APPS)
		return -ENOSPC;

	snprintf(lk.name, sizeof(lk.name), "%s", name);
	if (!ioctl(qsee, GTS7XL_QSEE_LOOKUP, &lk) && lk.app_id) {
		ld.app_id = lk.app_id;
	} else {
		img = read_image(name, &ld.mdt_len, &ld.img_len);
		if (!img) {
			fprintf(stderr, "fplegacy: no image for %s in %s\n", name, image_dir);
			return -ENOENT;
		}
		ld.image = (uintptr_t)img;
		if (ioctl(qsee, GTS7XL_QSEE_LOAD, &ld)) {
			fprintf(stderr, "fplegacy: load %s (%u bytes): %s\n", name, ld.img_len,
				strerror(errno));
			free(img);
			return -EIO;
		}
		free(img);
	}
	apps[slot].id = ld.app_id;
	snprintf(apps[slot].name, sizeof(apps[slot].name), "%s", name);
	fprintf(stderr, "fplegacy: start %s: app id %u\n", name, ld.app_id);
	return slot + 1;
}

static int send_cmd(unsigned int h, void *req, uint32_t req_len, void *rsp, uint32_t rsp_len)
{
	struct gts7xl_qsee_send s = { 0 };

	if (!h || h > MAX_APPS || !apps[h - 1].id)
		return -EINVAL;
	s.app_id = apps[h - 1].id;
	s.req_len = req_len;
	s.rsp_len = rsp_len;
	s.req = (uintptr_t)req;
	s.rsp = (uintptr_t)rsp;
	if (ioctl(qsee, GTS7XL_QSEE_SEND, &s)) {
		fprintf(stderr, "fplegacy: send to %s (cmd %08x [%08x %08x %08x], req %u, rsp %u): %s\n",
			apps[h - 1].name, req_len >= 4 ? *(uint32_t *)req : 0,
			req_len > 4 ? ((uint32_t *)req)[1] : 0, req_len > 8 ? ((uint32_t *)req)[2] : 0,
			req_len > 12 ? ((uint32_t *)req)[3] : 0, req_len, rsp_len,
			strerror(errno));
		return -EIO;
	}
	if (getenv("FPLEGACY_TRACE"))
		fprintf(stderr, "fplegacy: %s cmd %08x [%08x %08x %08x %08x] (req %u rsp %u) -> rsp %08x %08x %08x %08x\n",
			apps[h - 1].name, req_len >= 4 ? *(uint32_t *)req : 0,
			req_len > 4 ? ((uint32_t *)req)[1] : 0, req_len > 8 ? ((uint32_t *)req)[2] : 0,
			req_len > 12 ? ((uint32_t *)req)[3] : 0, req_len > 16 ? ((uint32_t *)req)[4] : 0,
			req_len, rsp_len,
			((uint32_t *)rsp)[0], rsp_len > 4 ? ((uint32_t *)rsp)[1] : 0,
			rsp_len > 8 ? ((uint32_t *)rsp)[2] : 0, rsp_len > 12 ? ((uint32_t *)rsp)[3] : 0);
	return 0;
}

static void serve(int c)
{
	uint32_t hdr[4];
	int32_t reply[3];

	while (!read_all(c, hdr, sizeof(hdr))) {
		uint32_t op = hdr[0], h = hdr[1], a = hdr[2], b = hdr[3];
		unsigned char *req = NULL, *rsp = NULL;
		char name[64] = "";
		int st = 0;

		reply[1] = h;
		reply[2] = 0;
		switch (op) {
		case OP_START:
			if (b >= sizeof(name) || read_all(c, name, b))
				return;
			name[b] = 0;
			pthread_mutex_lock(&lock);
			st = start_app(name);
			pthread_mutex_unlock(&lock);
			reply[1] = st > 0 ? st : 0;
			st = st > 0 ? 0 : st;
			break;
		case OP_SEND:
		case OP_SEND_RSP:
			if (a > MAX_BUF || b > MAX_BUF)
				return;
			req = calloc(1, a ?: 1);
			rsp = calloc(1, b ?: 1);
			if (!req || !rsp || read_all(c, req, a) || (op == OP_SEND_RSP && read_all(c, rsp, b))) {
				free(req);
				free(rsp);
				return;
			}
			pthread_mutex_lock(&lock);
			st = send_cmd(h, req, a, rsp, b);
			pthread_mutex_unlock(&lock);
			reply[2] = st ? 0 : a + b;
			break;
		case OP_SHUTDOWN:
			/* The TA stays loaded: the HAL starts it again on its next open */
			break;
		case OP_BANDWIDTH:
			break;
		default:
			st = -EINVAL;
		}
		reply[0] = st;
		if (write_all(c, reply, sizeof(reply)) ||
		    (reply[2] && (write_all(c, rsp, b) || write_all(c, req, a)))) {
			free(req);
			free(rsp);
			return;
		}
		free(req);
		free(rsp);
	}
}

static void *client(void *arg)
{
	int c = (int)(intptr_t)arg;

	serve(c);
	close(c);
	return NULL;
}

/*
 * Power the GW9558, pulse its reset and vote the SE7 SPI clock (Samsung's
 * goodix_fp ioctls), for as long as this daemon, and so the TA, lives: the TA
 * configures the sensor once, and a power cycle under a loaded TA makes every
 * later session fail (error 1003).
 */
static int sensor_on(void)
{
	int fd = open("/dev/goodix_fp", O_RDWR | O_CLOEXEC);
	uint32_t hz = 25000000;

	if (fd < 0) {
		perror("fplegacy: /dev/goodix_fp");
		return -1;
	}
	if (ioctl(fd, _IO('g', 7)) || ioctl(fd, _IO('g', 2)) || ioctl(fd, _IOW('g', 5, uint32_t), &hz))
		perror("fplegacy: sensor power");
	return fd;	/* kept open: closing it drops the votes */
}

int main(int argc, char **argv)
{
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	const char *sock = argc > 1 ? argv[1] : "/run/gts7xl-fp/qseecom.sock";
	int s;

	if (argc > 2)
		image_dir = argv[2];
	sensor_on();
	qsee = open("/dev/gts7xl-qsee", O_RDWR | O_CLOEXEC);
	if (qsee < 0) {
		perror("fplegacy: /dev/gts7xl-qsee");
		return 1;
	}
	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock);
	unlink(sock);
	s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0 || bind(s, (struct sockaddr *)&sa, sizeof(sa)) || listen(s, 4)) {
		perror("fplegacy: socket");
		return 1;
	}
	chmod(sock, 0600);
	fprintf(stderr, "fplegacy: ready on %s, TAs from %s\n", sock, image_dir);
	for (;;) {
		int c = accept(s, NULL, NULL);
		pthread_t t;

		if (c < 0)
			continue;
		if (pthread_create(&t, NULL, client, (void *)(intptr_t)c))
			close(c);
		else
			pthread_detach(t);
	}
}
