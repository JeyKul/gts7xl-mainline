# USB Gadgets for the rootfs overlay: make -C gadget install DESTDIR=../rootfs/overlay
# (CI cross-builds gts7xl-gud with aarch64-linux-gnu-gcc against Ubuntu's arm64 libs)
ifeq ($(origin CC),default)
CC = aarch64-linux-gnu-gcc
endif

all:
	$(MAKE) -C gud CC="$(CC)"

install: all
	install -Dm755 gts7xl-gadgetd $(DESTDIR)/usr/local/sbin/gts7xl-gadgetd
	install -Dm755 gts7xl-gadget $(DESTDIR)/usr/local/bin/gts7xl-gadget
	install -Dm755 gts7xl-padoverlay $(DESTDIR)/usr/local/bin/gts7xl-padoverlay
	install -Dm755 gts7xl-uac2-bridge $(DESTDIR)/usr/local/bin/gts7xl-uac2-bridge
	install -Dm755 gud/gts7xl-gud $(DESTDIR)/usr/local/bin/gts7xl-gud
	install -Dm644 gts7xl-gadgetd.service $(DESTDIR)/etc/systemd/system/gts7xl-gadgetd.service
	install -Dm644 gts7xl-padoverlay.service $(DESTDIR)/usr/lib/systemd/user/gts7xl-padoverlay.service
	install -Dm644 gts7xl-uac2-bridge.service $(DESTDIR)/usr/lib/systemd/user/gts7xl-uac2-bridge.service
	install -Dm644 gud/gts7xl-gud.service $(DESTDIR)/usr/lib/systemd/user/gts7xl-gud.service
	install -Dm644 org.gts7xl.Gadget.conf $(DESTDIR)/usr/share/dbus-1/system.d/org.gts7xl.Gadget.conf
	install -Dm644 org.gts7xl.gadget.policy $(DESTDIR)/usr/share/polkit-1/actions/org.gts7xl.gadget.policy
	install -Dm644 org.gts7xl.Gadget.desktop $(DESTDIR)/usr/share/applications/org.gts7xl.Gadget.desktop

clean:
	$(MAKE) -C gud clean
