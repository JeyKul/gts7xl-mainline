# Cross-build: make CC=aarch64-linux-gnu-gcc SYSROOT=../../../arch/sysroot
CC ?= cc
SYSROOT ?=
WLP = /usr/share/wayland-protocols
GEN = xdg-shell-client-protocol.h xdg-shell-protocol.c viewporter-client-protocol.h viewporter-protocol.c
CFLAGS += -O2 -Wall -I. $(if $(SYSROOT),--sysroot=$(SYSROOT) -idirafter $(SYSROOT)/usr/include)
LDFLAGS += $(if $(SYSROOT),--sysroot=$(SYSROOT) -B$(SYSROOT)/usr/lib)

gts7xl-gud: gts7xl-gud.c gud.h $(GEN)
	$(CC) $(CFLAGS) -o $@ gts7xl-gud.c xdg-shell-protocol.c viewporter-protocol.c $(LDFLAGS) -lwayland-client -llz4 -lpthread

xdg-shell-client-protocol.h: $(WLP)/stable/xdg-shell/xdg-shell.xml
	wayland-scanner client-header $< $@
xdg-shell-protocol.c: $(WLP)/stable/xdg-shell/xdg-shell.xml
	wayland-scanner private-code $< $@
viewporter-client-protocol.h: $(WLP)/stable/viewporter/viewporter.xml
	wayland-scanner client-header $< $@
viewporter-protocol.c: $(WLP)/stable/viewporter/viewporter.xml
	wayland-scanner private-code $< $@

clean:
	rm -f gts7xl-gud $(GEN)
