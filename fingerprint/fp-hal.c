// SPDX-License-Identifier: MIT
/*
 * Drive Samsung's legacy fingerprint HAL (fingerprint.default.so) outside
 * Android. Commands on stdin, one per line; HAL callbacks on stdout as
 *   msg <type> <hex words>
 * Commands: group <gid> <path> | preenroll | enroll <gid> <timeout> <hat hex>
 *           postenroll | auth <op id> <gid> | cancel | enumerate
 *           remove <gid> <fid> | authid | quit
 * Built against link-time stubs (see Makefile); runs on the tablet's bionic.
 */
#include <stdint.h>
#include <stddef.h>

int printf(const char *, ...);
int fflush(void *);
char *fgets(char *, int, void *);
unsigned long strtoul(const char *, char **, int);
int strcmp(const char *, const char *);
void *memset(void *, int, size_t);
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
char *dlerror(void);
extern void *stdout, *stdin;

#define RTLD_NOW	2

struct hw_module_t;
struct hw_device_t;

struct hw_module_methods_t {
	int (*open)(const struct hw_module_t *, const char *, struct hw_device_t **);
};

struct hw_module_t {
	uint32_t tag;
	uint16_t module_api_version;
	uint16_t hal_api_version;
	const char *id;
	const char *name;
	const char *author;
	struct hw_module_methods_t *methods;
	void *dso;
	uint64_t reserved[32 - 7];
};

struct hw_device_t {
	uint32_t tag;
	uint32_t version;
	struct hw_module_t *module;
	uint64_t reserved[12];
	int (*close)(struct hw_device_t *);
};

typedef void (*notify_t)(const void *msg);

struct fingerprint_device {
	struct hw_device_t common;
	notify_t notify;
	int (*set_notify)(struct fingerprint_device *, notify_t);
	uint64_t (*pre_enroll)(struct fingerprint_device *);
	int (*enroll)(struct fingerprint_device *, const void *hat, uint32_t gid, uint32_t timeout);
	int (*post_enroll)(struct fingerprint_device *);
	uint64_t (*get_authenticator_id)(struct fingerprint_device *);
	int (*cancel)(struct fingerprint_device *);
	int (*enumerate)(struct fingerprint_device *);
	int (*remove)(struct fingerprint_device *, uint32_t gid, uint32_t fid);
	int (*set_active_group)(struct fingerprint_device *, uint32_t gid, const char *path);
	int (*authenticate)(struct fingerprint_device *, uint64_t op, uint32_t gid);
	void *reserved[4];
};

/* fingerprint_msg_t: int32 type, then a union of at most 8 + 69 bytes */
static void on_msg(const void *m)
{
	const int32_t *w = m;
	int i;

	printf("msg %d", w[0]);
	for (i = 2; i < 2 + 20; i++)
		printf(" %08x", (uint32_t)w[i]);
	printf("\n");
	fflush(stdout);
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* split a line in place into at most 4 words */
static int words(char *s, char **w)
{
	int n = 0;

	while (*s && n < 4) {
		while (*s == ' ' || *s == '\n')
			*s++ = 0;
		if (!*s)
			break;
		w[n++] = s;
		while (*s && *s != ' ' && *s != '\n')
			s++;
	}
	if (*s == ' ' || *s == '\n')
		*s = 0;
	return n;
}

int main(void)
{
	const char *lib = "/vendor/lib64/hw/fingerprint.default.so";
	struct fingerprint_device *dev = NULL;
	struct hw_module_t *mod;
	unsigned char hat[69];
	char line[1024], *w[4];
	void *h;
	int r, n, i;

	h = dlopen(lib, RTLD_NOW);
	if (!h) {
		printf("err dlopen %s\n", dlerror());
		return 1;
	}
	mod = dlsym(h, "HMI");
	if (!mod) {
		printf("err no HMI\n");
		return 1;
	}
	printf("module %s by %s, api %x\n", mod->name, mod->author, mod->module_api_version);
	fflush(stdout);
	r = mod->methods->open(mod, "fingerprint", (struct hw_device_t **)&dev);
	printf("open %d version %x\n", r, dev ? dev->common.version : 0);
	fflush(stdout);
	if (r || !dev)
		return 1;
	r = dev->set_notify(dev, on_msg);
	printf("set_notify %d\nready\n", r);
	fflush(stdout);

	while (fgets(line, sizeof(line), stdin)) {
		n = words(line, w);
		if (!n)
			continue;
		if (!strcmp(w[0], "group") && n == 3) {
			r = dev->set_active_group(dev, strtoul(w[1], 0, 0), w[2]);
		} else if (!strcmp(w[0], "preenroll")) {
			printf("challenge %llx\n", (unsigned long long)dev->pre_enroll(dev));
			r = 0;
		} else if (!strcmp(w[0], "enroll") && n >= 3) {
			memset(hat, 0, sizeof(hat));
			for (i = 0; n == 4 && i < 69 && w[3][2 * i] && w[3][2 * i + 1]; i++)
				hat[i] = hexval(w[3][2 * i]) << 4 | hexval(w[3][2 * i + 1]);
			r = dev->enroll(dev, hat, strtoul(w[1], 0, 0), strtoul(w[2], 0, 0));
		} else if (!strcmp(w[0], "postenroll")) {
			r = dev->post_enroll(dev);
		} else if (!strcmp(w[0], "auth") && n == 3) {
			r = dev->authenticate(dev, strtoul(w[1], 0, 0), strtoul(w[2], 0, 0));
		} else if (!strcmp(w[0], "cancel")) {
			r = dev->cancel(dev);
		} else if (!strcmp(w[0], "enumerate")) {
			r = dev->enumerate(dev);
		} else if (!strcmp(w[0], "remove") && n == 3) {
			r = dev->remove(dev, strtoul(w[1], 0, 0), strtoul(w[2], 0, 0));
		} else if (!strcmp(w[0], "authid")) {
			printf("authid %llx\n", (unsigned long long)dev->get_authenticator_id(dev));
			r = 0;
		} else if (!strcmp(w[0], "quit")) {
			break;
		} else {
			printf("err unknown %s\n", w[0]);
			fflush(stdout);
			continue;
		}
		printf("ret %s %d\n", w[0], r);
		fflush(stdout);
	}
	dev->common.close(&dev->common);
	return 0;
}
