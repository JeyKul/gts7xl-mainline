// SPDX-License-Identifier: BSD-3-Clause
/*
 * libQSEEComAPI.so for Samsung's fingerprint stack outside Android (bionic).
 *
 * Implements the five calls libbauthtzcommon.so imports and forwards them to
 * gts7xl-fpqsee over a Unix socket; see fpqsee.c for the wire format. Callers
 * only see the public part of the handle: the shared buffer pointer, which
 * request and response pointers usually point into.
 */
#include <stdint.h>
#include <stddef.h>

typedef long ssize_t;

int socket(int, int, int);
int connect(int, const void *, unsigned int);
ssize_t read(int, void *, size_t);
ssize_t write(int, const void *, size_t);
int close(int);
void *calloc(size_t, size_t);
void free(void *);
size_t strlen(const char *);
int __android_log_print(int, const char *, const char *, ...);
int dprintf(int, const char *, ...);

#define AF_UNIX		1
#define SOCK_STREAM	1
#define SOCK_CLOEXEC	02000000
#define LOG_INFO	4
#define LOG_ERROR	6
#define TAG		"gts7xl-qseecom"

#ifndef SOCK_PATH
#define SOCK_PATH	"/run/gts7xl-fp/qseecom.sock"
#endif

struct QSEECom_handle {
	unsigned char *ion_sbuffer;
};

/* the public handle first, so callers can treat it as theirs */
struct shim_handle {
	struct QSEECom_handle pub;
	uint32_t id;
	uint32_t sb_size;
	int fd;
};

struct sockaddr_un {
	uint16_t sun_family;
	char sun_path[108];
};

static int full(ssize_t (*io)(int, void *, size_t), int fd, void *buf, size_t len)
{
	char *p = buf;

	while (len) {
		ssize_t n = io(fd, p, len);

		if (n <= 0)
			return -1;
		p += n;
		len -= (size_t)n;
	}
	return 0;
}

static int rd(int fd, void *buf, size_t len)
{
	return full(read, fd, buf, len);
}

static int wr(int fd, const void *buf, size_t len)
{
	return full((ssize_t (*)(int, void *, size_t))write, fd, (void *)buf, len);
}

static int dial(void)
{
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	const char *p = SOCK_PATH;
	int i, fd;

	for (i = 0; p[i] && i < 107; i++)
		sa.sun_path[i] = p[i];
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	if (connect(fd, &sa, sizeof(sa))) {
		close(fd);
		return -1;
	}
	return fd;
}

/* one request, one fixed reply header; returns the status */
static int call(int fd, uint32_t op, uint32_t id, uint32_t a, uint32_t b,
		const void *payload, uint32_t plen, int32_t reply[3])
{
	uint32_t hdr[4] = { op, id, a, b };

	if (wr(fd, hdr, sizeof(hdr)) || (plen && wr(fd, payload, plen)) ||
	    rd(fd, reply, 3 * sizeof(int32_t)))
		return -1;
	return reply[0];
}

static int start(struct QSEECom_handle **out, const char *name, uint32_t sb_size)
{
	struct shim_handle *h;
	int32_t reply[3];
	uint32_t len = (uint32_t)strlen(name);

	if (!out || !name)
		return -1;
	h = calloc(1, sizeof(*h));
	if (!h)
		return -1;
	h->pub.ion_sbuffer = calloc(1, sb_size ? sb_size : 4096);
	h->sb_size = sb_size;
	h->fd = dial();
	if (!h->pub.ion_sbuffer || h->fd < 0 ||
	    call(h->fd, 1, 0, sb_size, len, name, len, reply) || !reply[1]) {
		__android_log_print(LOG_ERROR, TAG, "start_app %s failed", name);
		if (h->fd >= 0)
			close(h->fd);
		free(h->pub.ion_sbuffer);
		free(h);
		return -1;
	}
	h->id = (uint32_t)reply[1];
	__android_log_print(LOG_INFO, TAG, "start_app %s -> %u (sb %u)", name, h->id, sb_size);
	dprintf(2, "shim: start_app %s -> %u (sb %u)\n", name, h->id, sb_size);
	*out = &h->pub;
	return 0;
}

int QSEECom_start_app(struct QSEECom_handle **handle, const char *path,
		      const char *fname, uint32_t sb_size)
{
	(void)path;	/* the daemon reads the TA from its own firmware directory */
	return start(handle, fname, sb_size);
}

int QSEECom_start_app_V2(struct QSEECom_handle **handle, const char *appname,
			 unsigned char *trustlet, uint32_t tlen, uint32_t sb_size)
{
	(void)trustlet;
	__android_log_print(LOG_INFO, TAG, "start_app_V2 %s (%u bytes given, loading by name)",
			    appname, tlen);
	return start(handle, appname, sb_size);
}

int QSEECom_shutdown_app(struct QSEECom_handle **handle)
{
	struct shim_handle *h;
	int32_t reply[3];

	if (!handle || !*handle)
		return -1;
	h = (struct shim_handle *)*handle;
	call(h->fd, 3, h->id, 0, 0, 0, 0, reply);
	close(h->fd);
	free(h->pub.ion_sbuffer);
	free(h);
	*handle = 0;
	return 0;
}

int QSEECom_send_cmd(struct QSEECom_handle *handle, void *send_buf, uint32_t sbuf_len,
		     void *rcv_buf, uint32_t rbuf_len)
{
	struct shim_handle *h = (struct shim_handle *)handle;
	int32_t reply[3];

	if (!h || !send_buf || !rcv_buf)
		return -1;
	dprintf(2, "shim: send sb=%u req@%ld len %u rsp@%ld len %u\n", h->sb_size,
		(long)((unsigned char *)send_buf - h->pub.ion_sbuffer), sbuf_len,
		(long)((unsigned char *)rcv_buf - h->pub.ion_sbuffer), rbuf_len);
	/* The response area too: the HAL can stage input there, as in stock's sb */
	if (wr(h->fd, (uint32_t[4]){ 5, h->id, sbuf_len, rbuf_len }, 16) || wr(h->fd, send_buf, sbuf_len) ||
	    wr(h->fd, rcv_buf, rbuf_len) || rd(h->fd, reply, 3 * sizeof(int32_t)) || reply[0]) {
		__android_log_print(LOG_ERROR, TAG, "send_cmd failed: %d", reply[0]);
		return -1;
	}
	if ((uint32_t)reply[2] != sbuf_len + rbuf_len ||
	    rd(h->fd, rcv_buf, rbuf_len) || rd(h->fd, send_buf, sbuf_len))
		return -1;
	return 0;
}

int QSEECom_set_bandwidth(struct QSEECom_handle *handle, unsigned char high)
{
	(void)handle;
	(void)high;
	return 0;
}
