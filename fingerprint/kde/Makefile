# Cross-build: make CC=aarch64-linux-gnu-gcc SYSROOT=../../../arch/sysroot
CC ?= cc
SYSROOT ?=
PROTO = wlr-layer-shell-unstable-v1 kde-lockscreen-overlay-v1
XDG_SHELL ?= /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
GEN = $(PROTO:%=%-client-protocol.h) $(PROTO:%=%-protocol.c) xdg-shell-protocol.c xdg-shell-client-protocol.h
CFLAGS += -O2 -Wall -I. $(if $(SYSROOT),--sysroot=$(SYSROOT) -idirafter $(SYSROOT)/usr/include)
LDFLAGS += $(if $(SYSROOT),--sysroot=$(SYSROOT) -B$(SYSROOT)/usr/lib)

gts7xl-fpspot-wl: fpspot-wl.c $(GEN)
	$(CC) $(CFLAGS) -o $@ fpspot-wl.c $(filter %.c,$(GEN)) $(LDFLAGS) -lwayland-client -lm

%-client-protocol.h: protocols/%.xml
	wayland-scanner client-header $< $@
%-protocol.c: protocols/%.xml
	wayland-scanner private-code $< $@
xdg-shell-client-protocol.h: $(XDG_SHELL)
	wayland-scanner client-header $< $@
xdg-shell-protocol.c: $(XDG_SHELL)
	wayland-scanner private-code $< $@

clean:
	rm -f gts7xl-fpspot-wl $(GEN)
