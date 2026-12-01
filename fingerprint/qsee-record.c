// SPDX-License-Identifier: MIT
/*
 * Record what Samsung's stock libQSEEComAPI.so asks of /dev/qseecom.
 *
 * Built twice from this file (see Makefile):
 *  - libion.so (QR_ION): ION buffers become memfds the recorder can read back.
 *  - qsee-record (QR_MAIN): loads the stock library, intercepts ioctl() on the
 *    fake /dev/qseecom through LD_PRELOAD of itself... simpler: it exports
 *    ioctl() and is the executable, so the dynamic linker resolves the stock
 *    library's ioctl calls to it first.
 * Every qseecom ioctl is logged with its argument bytes; ION buffers named in
 * a load request are written to /tmp/qr-<n>.bin. Answers are fake successes.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

typedef long ssize_t;
long syscall(long, ...);
int dprintf(int, const char *, ...);
int snprintf(char *, size_t, const char *, ...);
int open(const char *, int, ...);
int close(int);
ssize_t write(int, const void *, size_t);
ssize_t readlink(const char *, char *, size_t);
int strcmp(const char *, const char *);
void *mmap(void *, size_t, int, int, int, long);
int munmap(void *, size_t);
int memfd_create(const char *, unsigned int);
int ftruncate(int, long);
long lseek(int, long, int);

#define NR_ioctl	29

#ifdef QR_ION
int ion_open(void) { return open("/dev/null", 2); }
int ion_close(int fd) { return close(fd); }
int ion_alloc_fd(int fd, size_t len, size_t align, unsigned int heap_mask,
		 unsigned int flags, int *handle_fd)
{
	int m = memfd_create("ion", 0);

	(void)fd;
	dprintf(2, "qr: ion_alloc_fd len %zu align %zu heaps %#x flags %#x -> fd %d\n",
		len, align, heap_mask, flags, m);
	if (m < 0 || ftruncate(m, (long)len))
		return -1;
	*handle_fd = m;
	return 0;
}
#endif

#ifdef QR_MAIN
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
char *dlerror(void);

static int is_qseecom(int fd)
{
	char p[64], t[64];
	ssize_t n;

	snprintf(p, sizeof(p), "/proc/self/fd/%d", fd);
	n = readlink(p, t, sizeof(t) - 1);
	if (n <= 0)
		return 0;
	t[n] = 0;
	return !strcmp(t, "/dev/qseecom");
}

static int dumps;

static void dump_fd(int fd)
{
	char name[64];
	long len = lseek(fd, 0, 2);
	void *p;
	int o;

	if (len <= 0)
		return;
	p = mmap(0, (size_t)len, 1, 1, fd, 0);
	if (p == (void *)-1)
		return;
	snprintf(name, sizeof(name), "/tmp/qr-%d.bin", dumps++);
	o = open(name, 01 | 0100 | 01000, 0644);
	write(o, p, (size_t)len);
	close(o);
	munmap(p, (size_t)len);
	dprintf(2, "qr:   fd %d (%ld bytes) saved to %s\n", fd, len, name);
}

static uint32_t next_app_id = 40;
static int getenv_fail = 1;

int ioctl(int fd, int req, ...)
{
	va_list ap;
	unsigned char *arg;
	unsigned int nr = req & 0xff, size = (req >> 16) & 0x3fff, i;

	va_start(ap, req);
	arg = va_arg(ap, unsigned char *);
	va_end(ap);
	if (!is_qseecom(fd)) {
		/* DMA_BUF_IOCTL_SYNC on an "ION" memfd: nothing to sync */
		if (((req >> 8) & 0xff) == 'b')
			return 0;
		i = (unsigned int)syscall(NR_ioctl, fd, req, arg);
		if ((int)i < 0)
			dprintf(2, "qr: other ioctl fd %d req %#x -> %d\n", fd, req, (int)i);
		return (int)i;
	}

	dprintf(2, "qr: qseecom ioctl nr %u size %u:", nr, size);
	for (i = 0; arg && i < size && i < 96; i++)
		dprintf(2, "%s%02x", i % 4 ? "" : " ", arg[i]);
	dprintf(2, "\n");

	/* QSEECOM_IOCTL_LOAD_APP_REQ (3): mdt_len, img_len, ifd_data_fd, name[32] */
	if (nr == 3 && arg) {
		uint32_t *w = (uint32_t *)arg;

		dprintf(2, "qr:   load %s mdt_len %u img_len %u fd %d\n",
			(char *)(arg + 12), w[0], w[1], (int)w[2]);
		dump_fd((int)w[2]);
		/* the app id comes back in the last word */
		w[(size / 4) - 1] = next_app_id++;
	}
	/* QSEECOM_IOCTL_LOAD_APP_REQ (7): fail, to see stock's fallback */
	if (nr == 7 && getenv_fail)
		return -1;
	/* QSEECOM_IOCTL_GET_QSEOS_VERSION_REQ: this tablet's QSEE */
	if (nr == 10 && arg)
		*(uint32_t *)arg = 0x1402000;
	/* QSEECOM_IOCTL_APP_LOADED_QUERY_REQ: answer "not loaded" */
	if (nr == 23)
		return -1;
	return 0;
}

struct QSEECom_handle { unsigned char *ion_sbuffer; };

int main(int argc, char **argv)
{
	int (*start)(struct QSEECom_handle **, const char *, const char *, uint32_t);
	struct QSEECom_handle *h = 0;
	void *lib;
	int r;

	lib = dlopen("/stock/libQSEEComAPI.so", 2);
	if (!lib) {
		dprintf(2, "qr: dlopen: %s\n", dlerror());
		return 1;
	}
	start = dlsym(lib, "QSEECom_start_app");
	r = start(&h, "/vendor/firmware_mnt/image", argc > 1 ? argv[1] : "securefp", 4194624);
	dprintf(2, "qr: QSEECom_start_app = %d, handle %p\n", r, (void *)h);
	return 0;
}
#endif
