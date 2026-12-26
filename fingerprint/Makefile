# Bionic (Android) pieces of the fingerprint stack, without the NDK: clang + lld.
# Link-time stubs only; at run time the tablet's own bionic is used.
BCC = clang --target=aarch64-linux-android30 -fuse-ld=lld
BCFLAGS = -O2 -Wall -nostdlibinc -ffreestanding -fno-stack-protector
O = out
# fplegacy and the KDE overlay are ordinary Linux (glibc) programs
LINUX_CC ?= cc
LINUX_CFLAGS ?= -O2 -Wall

all: $(O)/libQSEEComAPI.so $(O)/fp-hal $(O)/libgts7xlprop.so $(O)/libqseelog.so

$(O)/stub/libc.so $(O)/stub/liblog.so $(O)/stub/libdl.so:
	mkdir -p $(O)/stub
	for f in socket connect read write close calloc malloc free strlen strcmp printf fprintf fflush \
		usleep sleep pthread_create __libc_init __stack_chk_fail memset memcpy fgets atoi strtoul \
		snprintf getpid mkdir dprintf open; do echo "void $$f(void) {}"; done > $(O)/stub/libc.c
	echo "void *stdout; void *stderr; void *stdin;" >> $(O)/stub/libc.c
	$(BCC) -shared -nostdlib -fPIC -fno-builtin -w -Wl,-soname,libc.so -o $(O)/stub/libc.so $(O)/stub/libc.c
	echo "void __android_log_print(void) {}" > $(O)/stub/liblog.c
	$(BCC) -shared -nostdlib -fPIC -Wl,-soname,liblog.so -o $(O)/stub/liblog.so $(O)/stub/liblog.c
	printf 'void dlopen(void) {}\nvoid dlsym(void) {}\nvoid dlerror(void) {}\n' > $(O)/stub/libdl.c
	$(BCC) -shared -nostdlib -fPIC -Wl,-soname,libdl.so -o $(O)/stub/libdl.so $(O)/stub/libdl.c

$(O)/libQSEEComAPI.so: qseecom-shim.c $(O)/stub/libc.so $(O)/stub/liblog.so
	$(BCC) $(BCFLAGS) -fPIC -shared -nostdlib -Wl,-soname,libQSEEComAPI.so \
		-o $@ qseecom-shim.c -L$(O)/stub -lc -llog

$(O)/libgts7xlprop.so: prop-shim.c $(O)/stub/libc.so
	$(BCC) $(BCFLAGS) -fPIC -shared -nostdlib -Wl,-soname,libgts7xlprop.so \
		-o $@ prop-shim.c -L$(O)/stub -lc

$(O)/libqseelog.so: qsee-log.c $(O)/stub/libc.so $(O)/stub/libdl.so
	$(BCC) $(BCFLAGS) -fPIC -shared -nostdlib -Wl,-soname,libqseelog.so \
		-o $@ qsee-log.c -L$(O)/stub -lc -ldl

$(O)/fp-hal: ../gnss/start.S fp-hal.c $(O)/stub/libc.so $(O)/stub/libdl.so
	$(BCC) $(BCFLAGS) -fPIE -pie -nostdlib -Wl,--dynamic-linker=/system/bin/linker64 \
		-o $@ ../gnss/start.S fp-hal.c -L$(O)/stub -lc -ldl

$(O)/fplegacy: fplegacy.c
	mkdir -p $(O)
	$(LINUX_CC) $(LINUX_CFLAGS) -pthread -o $@ fplegacy.c $(LDFLAGS)

fpspot-wl:
	$(MAKE) -C kde CC="$(LINUX_CC)"

# The packaged stack (gts7xl-fingerprint): make install DESTDIR=...
# Samsung's HAL itself is never here: gts7xl-fp-extract builds its Android
# root from the tablet's own firmware into /var/lib/gts7xl-fp/root
L = $(DESTDIR)/usr/lib/gts7xl-fp
install: $(O)/libQSEEComAPI.so $(O)/fp-hal $(O)/libgts7xlprop.so $(O)/fplegacy fpspot-wl
	install -Dm755 $(O)/fp-hal $(L)/fp-hal
	install -Dm644 $(O)/libQSEEComAPI.so $(L)/libQSEEComAPI.so
	install -Dm644 $(O)/libgts7xlprop.so $(L)/libgts7xlprop.so
	install -Dm755 $(O)/fplegacy $(L)/fplegacy
	install -Dm755 fp-setup $(L)/fp-setup
	install -Dm755 gts7xl-fpbridge $(L)/gts7xl-fpbridge
	install -Dm644 systemd/gts7xl-fplegacy.service $(DESTDIR)/usr/lib/systemd/system/gts7xl-fplegacy.service
	install -Dm644 systemd/gts7xl-fpbridge.service $(DESTDIR)/usr/lib/systemd/system/gts7xl-fpbridge.service
	install -Dm644 systemd/fprintd.service.d/gts7xl.conf $(DESTDIR)/usr/lib/systemd/system/fprintd.service.d/gts7xl.conf
	install -Dm644 gts7xl-fp.modprobe.conf $(DESTDIR)/usr/lib/modprobe.d/gts7xl-fp.conf
	install -Dm755 kde/gts7xl-fpspot-wl $(DESTDIR)/usr/bin/gts7xl-fpspot-wl
	install -Dm644 kde/gts7xl-fpspot.desktop $(DESTDIR)/usr/share/applications/gts7xl-fpspot.desktop
	install -Dm644 kde/gts7xl-fpspot.desktop $(DESTDIR)/etc/xdg/autostart/gts7xl-fpspot.desktop
	install -Dm644 gnome-extension/fpspot@gts7xl/metadata.json $(DESTDIR)/usr/share/gnome-shell/extensions/fpspot@gts7xl/metadata.json
	install -Dm644 gnome-extension/fpspot@gts7xl/extension.js $(DESTDIR)/usr/share/gnome-shell/extensions/fpspot@gts7xl/extension.js

clean:
	rm -rf $(O)
	$(MAKE) -C kde clean

.PHONY: all install clean fpspot-wl
