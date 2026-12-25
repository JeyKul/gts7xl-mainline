// SPDX-License-Identifier: BSD-3-Clause
/*
 * LD_PRELOAD around the stock libQSEEComAPI: log each QSEECom_send_cmd (first
 * request and response words), to compare the stock kernel's run with ours.
 */
#include <stdint.h>
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
int dprintf(int, const char *, ...);

struct QSEECom_handle;
typedef int (*send_t)(struct QSEECom_handle *, void *, uint32_t, void *, uint32_t);

int QSEECom_send_cmd(struct QSEECom_handle *h, void *req, uint32_t rl, void *rsp, uint32_t sl)
{
	static send_t real;
	const uint32_t *q = req, *p = rsp;
	int r;

	/* The HAL dlopen()s the real library: RTLD_NEXT from a preload cannot see it */
	if (!real)
		real = (send_t)dlsym(dlopen("libQSEEComAPI.so", 2), "QSEECom_send_cmd");
	r = real(h, req, rl, rsp, sl);
	dprintf(2, "qlog: %p cmd %08x [%08x %08x %08x %08x] (req %u rsp %u) -> %d rsp %08x %08x %08x %08x\n",
		(void *)h, q[0], rl > 4 ? q[1] : 0, rl > 8 ? q[2] : 0, rl > 12 ? q[3] : 0,
		rl > 16 ? q[4] : 0, rl, sl, r, p[0], sl > 4 ? p[1] : 0, sl > 8 ? p[2] : 0,
		sl > 12 ? p[3] : 0);
	return r;
}
