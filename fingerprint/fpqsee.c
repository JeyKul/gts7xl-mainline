// SPDX-License-Identifier: BSD-3-Clause
/*
 * gts7xl-fpqsee: the QSEECom calls of Samsung's fingerprint stack, served over
 * a Unix socket on top of mainline QCOMTEE (/dev/tee0).
 *
 * Android's libQSEEComAPI talks to a downstream /dev/qseecom. Mainline has no
 * such device, but QTEE's QSEECom compatibility objects do the same job: the
 * AppLoader service (UID 122) loads a signed TA from memory and returns a
 * controller whose operation 0 is QSEECom_send_cmd. The bionic replacement
 * libQSEEComAPI.so (qseecom-shim.c) forwards its five calls here.
 *
 * Wire format, all little endian, one request then one reply per call:
 *   request  u32 op, u32 handle, u32 a, u32 b, then payload
 *   reply    i32 status, u32 handle, u32 len, then payload
 * op 1 start:    a = shared buffer size, payload = TA name
 * op 2 send:     a = request length, b = response length, payload = request
 *                reply payload = response, then the request area as the TA left it
 * op 3 shutdown
 * op 4 bandwidth (accepted, no-op)
 */

#define _GNU_SOURCE

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "tests_private.h"

#define APP_LOADER_UID		122
#define LOAD_BUFFER_OP		1
#define LOAD_REGION_OP		0
#define SEND_CMD_OP		0
#define MAX_APPS		8
#define MAX_BUF			(16U << 20)
#define INLINE_MAX		0

#define OP_START	1
#define OP_SEND		2
#define OP_SHUTDOWN	3
#define OP_BANDWIDTH	4

static const char *image_dir = "/vendor/firmware_mnt/image";

static struct qcomtee_object *root, *loader;
static struct {
	struct qcomtee_object *ctl;
	struct qcomtee_object *mem;	/* the loaded image: QTEE keeps using it */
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

/* Join name.mdt and name.bNN into one ELF image, as the TA loader expects */
static unsigned char *load_image(const char *name, size_t *size)
{
	char path[512];
	unsigned char *mdt = NULL, *img = NULL;
	size_t mdt_len, img_len = 0;
	uint64_t phoff;
	uint16_t phentsize, phnum;
	FILE *f;
	int i;

	snprintf(path, sizeof(path), "%s/%s.mdt", image_dir, name);
	f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	mdt_len = ftell(f);
	fseek(f, 0, SEEK_SET);
	mdt = malloc(mdt_len);
	if (!mdt || fread(mdt, 1, mdt_len, f) != mdt_len || mdt_len < 64 ||
	    memcmp(mdt, "\x7f" "ELF\x02", 5)) {
		fclose(f);
		goto fail;
	}
	fclose(f);
	memcpy(&phoff, mdt + 0x20, 8);
	memcpy(&phentsize, mdt + 0x36, 2);
	memcpy(&phnum, mdt + 0x38, 2);
	if (phoff + (uint64_t)phentsize * phnum > mdt_len)
		goto fail;

	for (i = 0; i < phnum; i++) {
		const unsigned char *ph = mdt + phoff + i * phentsize;
		uint64_t off, filesz;
		unsigned char *seg;
		size_t end;

		memcpy(&off, ph + 8, 8);
		memcpy(&filesz, ph + 32, 8);
		if (!filesz)
			continue;
		end = off + filesz;
		if (end > MAX_BUF * 2)
			goto fail;
		if (end > img_len) {
			unsigned char *n = realloc(img, end);

			if (!n)
				goto fail;
			memset(n + img_len, 0, end - img_len);
			img = n;
			img_len = end;
		}
		seg = img + off;
		snprintf(path, sizeof(path), "%s/%s.b%02d", image_dir, name, i);
		f = fopen(path, "rb");
		if (f) {
			size_t n = fread(seg, 1, filesz, f);

			fclose(f);
			if (n != filesz)
				goto fail;
		} else if (off + filesz <= mdt_len) {
			memcpy(seg, mdt + off, filesz);
		} else {
			goto fail;
		}
	}
	free(mdt);
	*size = img_len;
	return img;
fail:
	free(mdt);
	free(img);
	return NULL;
}

static int start_app(const char *name)
{
	struct qcomtee_param p[4] = { 0 };
	struct qcomtee_object *mem = QCOMTEE_OBJECT_NULL;
	qcomtee_result_t res = QCOMTEE_ERROR;
	char dist[4096];
	unsigned char *img;
	size_t len;
	int slot;

	/*
	 * Unloading a TA and loading it again leaves the new instance defunct
	 * (QTEE answers -90 to its first request), so a TA stays loaded once
	 * started and later starts get the same instance, as long as we run.
	 */
	for (slot = 0; slot < MAX_APPS; slot++)
		if (apps[slot].ctl && !strcmp(apps[slot].name, name))
			return slot + 1;
	for (slot = 0; slot < MAX_APPS; slot++)
		if (!apps[slot].ctl)
			break;
	if (slot == MAX_APPS)
		return -ENOSPC;

	img = load_image(name, &len);
	if (!img) {
		fprintf(stderr, "fpqsee: no image for %s in %s\n", name, image_dir);
		return -ENOENT;
	}

	if (len > INLINE_MAX) {
		if (qcomtee_memory_object_alloc(len, root, &mem)) {
			free(img);
			return -ENOMEM;
		}
		memcpy(qcomtee_memory_object_addr(mem), img, len);
		p[0].attr = QCOMTEE_UBUF_INPUT;
		p[0].ubuf.addr = (void *)name;
		p[0].ubuf.size = strlen(name);
		p[1].attr = QCOMTEE_OBJREF_INPUT;
		p[1].object = mem;
		p[2].attr = QCOMTEE_OBJREF_OUTPUT;
		if (qcomtee_object_invoke(loader, LOAD_REGION_OP, p, 3, &res))
			res = QCOMTEE_ERROR;
		apps[slot].ctl = res == QCOMTEE_OK ? p[2].object : NULL;
		if (apps[slot].ctl)
			apps[slot].mem = mem;
		else
			qcomtee_object_refs_dec(mem);
	} else {
		p[0].attr = QCOMTEE_UBUF_INPUT;
		p[0].ubuf.addr = img;
		p[0].ubuf.size = len;
		p[1].attr = QCOMTEE_UBUF_INPUT;
		p[1].ubuf.addr = (void *)name;
		p[1].ubuf.size = strlen(name);
		p[2].attr = QCOMTEE_UBUF_OUTPUT;
		p[2].ubuf.addr = dist;
		p[2].ubuf.size = sizeof(dist);
		p[3].attr = QCOMTEE_OBJREF_OUTPUT;
		if (qcomtee_object_invoke(loader, LOAD_BUFFER_OP, p, 4, &res))
			res = QCOMTEE_ERROR;
		apps[slot].ctl = res == QCOMTEE_OK ? p[3].object : NULL;
	}
	free(img);
	fprintf(stderr, "fpqsee: start %s (%zu bytes): result %d\n", name, len, res);
	if (!apps[slot].ctl)
		return -EIO;
	snprintf(apps[slot].name, sizeof(apps[slot].name), "%s", name);
	return slot + 1;
}

static void shutdown_app(unsigned int h)
{
	if (h && h <= MAX_APPS && apps[h - 1].ctl)
		fprintf(stderr, "fpqsee: shutdown %s: kept loaded\n", apps[h - 1].name);
}

/* QSEECom_send_cmd on the compatibility controller, as stock maps it */
static int send_cmd(unsigned int h, void *req, uint32_t req_len, void *rsp, uint32_t rsp_len)
{
	/*
	 * QTEE refuses more than about 4 KB of inline data per direction.
	 * Experiment: send only the head of oversized buffers.
	 */
	uint32_t trim = getenv("FPQSEE_TRIM") ? (uint32_t)atoi(getenv("FPQSEE_TRIM")) : 0;
	if (trim) {
		if (req_len > trim)
			req_len = trim;
		if (rsp_len > trim)
			rsp_len = trim;
	}
	struct qcomtee_param p[10] = { 0 };
	qcomtee_result_t res = QCOMTEE_ERROR;
	uint32_t is64 = 1;
	int i;

	if (!h || h > MAX_APPS || !apps[h - 1].ctl)
		return -EINVAL;
	p[0].attr = QCOMTEE_UBUF_INPUT;
	p[0].ubuf.addr = req;
	p[0].ubuf.size = req_len;
	p[1].attr = QCOMTEE_UBUF_INPUT;
	p[1].ubuf.addr = rsp;
	p[1].ubuf.size = rsp_len;
	p[2].attr = QCOMTEE_UBUF_INPUT;
	p[3].attr = QCOMTEE_UBUF_INPUT;
	p[3].ubuf.addr = &is64;
	p[3].ubuf.size = sizeof(is64);
	p[4].attr = QCOMTEE_UBUF_OUTPUT;
	p[4].ubuf.addr = req;
	p[4].ubuf.size = req_len;
	p[5].attr = QCOMTEE_UBUF_OUTPUT;
	p[5].ubuf.addr = rsp;
	p[5].ubuf.size = rsp_len;
	for (i = 6; i < 10; i++) {
		p[i].attr = QCOMTEE_OBJREF_INPUT;
		p[i].object = QCOMTEE_OBJECT_NULL;
	}
	if (getenv("FPQSEE_DUMP")) {
		fprintf(stderr, "fpqsee: req");
		for (i = 0; i < (int)req_len && i < 128; i++)
			fprintf(stderr, "%s%02x", i % 16 ? "" : "\n  ", ((unsigned char *)req)[i]);
		fprintf(stderr, "\n");
	}
	i = qcomtee_object_invoke(apps[h - 1].ctl, SEND_CMD_OP, p, 10, &res);
	if (i) {
		fprintf(stderr, "fpqsee: send to %s (req %u, rsp %u): transport %d\n",
			apps[h - 1].name, req_len, rsp_len, i);
		return -EIO;
	}
	if (getenv("FPQSEE_TRACE"))
		fprintf(stderr, "fpqsee: %s cmd %08x %08x %08x (req %u rsp %u) -> %d rsp %08x %08x %08x %08x %08x %08x\n",
			apps[h - 1].name, ((uint32_t *)req)[0], req_len > 8 ? ((uint32_t *)req)[2] : 0,
			req_len > 12 ? ((uint32_t *)req)[3] : 0, req_len, rsp_len, res,
			((uint32_t *)rsp)[0], ((uint32_t *)rsp)[1], ((uint32_t *)rsp)[2],
			((uint32_t *)rsp)[3], rsp_len > 16 ? ((uint32_t *)rsp)[4] : 0,
			rsp_len > 20 ? ((uint32_t *)rsp)[5] : 0);
	if (res != QCOMTEE_OK) {
		fprintf(stderr, "fpqsee: send to %s (req %u, rsp %u, cmd %08x): result %d\n",
			apps[h - 1].name, req_len, rsp_len, req_len >= 4 ? *(uint32_t *)req : 0, res);
		return -EIO;
	}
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
			st = start_app(name);
			reply[1] = st > 0 ? st : 0;
			st = st > 0 ? 0 : st;
			break;
		case OP_SEND:
			if (a > MAX_BUF || b > MAX_BUF)
				return;
			req = calloc(1, a ?: 1);
			rsp = calloc(1, b ?: 1);
			if (!req || !rsp || read_all(c, req, a)) {
				free(req);
				free(rsp);
				return;
			}
			st = send_cmd(h, req, a, rsp, b);
			reply[2] = st ? 0 : a + b;
			break;
		case OP_SHUTDOWN:
			shutdown_app(h);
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

int main(int argc, char **argv)
{
	struct sockaddr_un sa = { .sun_family = AF_UNIX };
	struct qcomtee_object *env;
	const char *sock = argc > 1 ? argv[1] : "/run/gts7xl-fp/qseecom.sock";
	int s;

	if (argc > 2)
		image_dir = argv[2];

	root = test_get_root();
	if (root == QCOMTEE_OBJECT_NULL)
		return 1;
	env = test_get_client_env_object(root);
	if (env == QCOMTEE_OBJECT_NULL)
		return 1;
	loader = test_get_service_object(env, APP_LOADER_UID);
	if (loader == QCOMTEE_OBJECT_NULL)
		return 1;

	snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", sock);
	unlink(sock);
	s = socket(AF_UNIX, SOCK_STREAM, 0);
	if (s < 0 || bind(s, (struct sockaddr *)&sa, sizeof(sa)) || listen(s, 4)) {
		perror("fpqsee: socket");
		return 1;
	}
	chmod(sock, 0600);
	fprintf(stderr, "fpqsee: ready on %s, TAs from %s\n", sock, image_dir);

	for (;;) {
		int c = accept(s, NULL, NULL);

		if (c < 0)
			continue;
		serve(c);
		close(c);
	}
}
