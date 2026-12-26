#!/bin/bash
# Configure Arch inside its own chroot. Run by arch-install.sh and the installer.
# Reads NEW_USER and NEW_PASS (and optionally DESKTOP, LOCALE, XKB, KEYMAP) from
# /tmp/gts7xl-user, which is deleted straight away.
set -euo pipefail
. /tmp/gts7xl-user
rm -f /tmp/gts7xl-user
case "$NEW_USER" in
	[a-z_]*) ;;
	*) echo "bad user name"; exit 1 ;;
esac
LOCALE=${LOCALE:-en_US.UTF-8}; XKB=${XKB:-us}; KEYMAP=${KEYMAP:-us}
for v in "$LOCALE" "$XKB" "$KEYMAP"; do
	case "$v" in *[!A-Za-z0-9_.,-]*) echo "bad language setting $v"; exit 1 ;; esac
done
pacman-key --init
pacman-key --populate archlinuxarm
pacman -Rdd --noconfirm linux-aarch64 || true
DESKTOP=${DESKTOP:-gnome}
BASE="networkmanager libadwaita wireless-regdb iw pulseaudio pulseaudio-alsa pulseaudio-bluetooth bluez bluez-utils alsa-utils mesa swh-plugins sudo psmisc python python-dbus python-cairo iio-sensor-proxy python-gobject gtk4 libcamera libcamera-tools gst-plugin-libcamera gst-plugin-gtk4 gst-plugins-base gst-plugins-good gst-python v4l-utils vulkan-icd-loader vulkan-freedreno vulkan-tools linux-firmware libgpiod geoclue libnotify tuned tuned-ppd btrfs-progs cryptsetup"
# Galaxy Companion's front ends (the package lists them as optional)
KDE_COMPANION="pyside6 kirigami kirigami-addons"
GNOME="python-markdown-it-py gdm gnome-shell gnome-session gnome-settings-daemon gnome-control-center gnome-console gnome-text-editor gnome-system-monitor nautilus gnome-keyring gvfs xdg-desktop-portal-gnome adwaita-fonts"
case "$DESKTOP" in
gnome) PKGS="$GNOME"; DM=gdm ;;
kde) PKGS="plasma-desktop plasma-nm plasma-pa bluedevil kscreen konsole dolphin sddm $KDE_COMPANION"; DM=sddm ;;
kde-mobile) PKGS="plasma-mobile plasma-keyboard plasma-nm plasma-pa bluedevil konsole dolphin sddm $KDE_COMPANION"; DM=sddm ;;
phosh) PKGS="phosh phoc squeekboard gdm gnome-control-center gnome-console nautilus gnome-keyring adwaita-fonts"; DM=gdm ;;
*) echo "unknown desktop $DESKTOP"; exit 1 ;;
esac
# Optional kernel modules, see modules-repo/ in the project. Before the
# sync, so later installs find its database
grep -q '^\[gts7xl\]' /etc/pacman.conf || cat >> /etc/pacman.conf <<'CONF'

[gts7xl]
SigLevel = Optional TrustAll
Server = https://github.com/JeyKul/gts7xl-mainline/releases/download/modules
CONF
pacman -Syu --noconfirm --needed --overwrite '/etc/dconf/*' $BASE $PKGS
# S Pen remote and actions, keyboard cover keys, haptics: Galaxy Companion
# (github.com/agcarbajo/galaxy-companion), packaged in the [gts7xl] repo
pacman -S --noconfirm --needed galaxy-companion || echo "galaxy-companion is not in the [gts7xl] repo"
# Under-display fingerprint reader: fprintd + libfprint with the gts7xl driver, the
# TA service and bridge (fingerprint/ in the project). Samsung's HAL comes later
# from the tablet's own firmware (gts7xl-fp-extract, run by gts7xl-stock-blobs)
pacman -S --noconfirm --needed libfprint-gts7xl fprintd-gts7xl gts7xl-fingerprint ||
	echo "the fingerprint packages are not in the [gts7xl] repo"

# Sensor DSP client, see sensord/ in the project. gcc only for the build.
if [ -d /tmp/gts7xl-sensord-src ]; then
	pacman -Q gcc >/dev/null 2>&1 && HAD_GCC=1 || HAD_GCC=
	pacman -S --noconfirm --needed gcc make
	make -C /tmp/gts7xl-sensord-src install install-autostart
	[ -n "$HAD_GCC" ] || pacman -Rns --noconfirm gcc
	rm -rf /tmp/gts7xl-sensord-src
fi
userdel -r alarm 2>/dev/null || true
useradd -m -G wheel,video,input,audio,tty,network -s /bin/bash "$NEW_USER"
printf '%s:%s\n' "$NEW_USER" "$NEW_PASS" | chpasswd
unset NEW_PASS
passwd -l root
echo '%wheel ALL=(ALL:ALL) ALL' > /etc/sudoers.d/wheel
sed -i "s/^AutomaticLogin=.*/AutomaticLogin=$NEW_USER/" /etc/gdm/custom.conf
case "$DESKTOP" in
kde|kde-mobile)
	mkdir -p /etc/sddm.conf.d
	cat /etc/environment.gts7xl >> /etc/environment
	if [ "$DESKTOP" = kde ]; then SESSION=plasma; else SESSION=plasma-mobile; fi
	printf '[Autologin]\nUser=%s\nSession=%s\n' "$NEW_USER" "$SESSION" > /etc/sddm.conf.d/autologin.conf
	;;
phosh)
	mkdir -p /var/lib/AccountsService/users
	printf '[User]\nSession=phosh\n' > "/var/lib/AccountsService/users/$NEW_USER"
	;;
esac
echo gts7xl > /etc/hostname
printf 'en_US.UTF-8 UTF-8\n%s UTF-8\n' "$LOCALE" | sort -u > /etc/locale.gen; locale-gen
echo "LANG=$LOCALE" > /etc/locale.conf
echo "KEYMAP=$KEYMAP" > /etc/vconsole.conf
# Keyboard layout for X11 and the login screens, KDE and GNOME; a second layout toggles with Alt+Shift
XKB_OPTIONS=; case "$XKB" in *,*) XKB_OPTIONS=grp:alt_shift_toggle ;; esac
mkdir -p /etc/X11/xorg.conf.d
printf 'Section "InputClass"\n\tIdentifier "system-keyboard"\n\tMatchIsKeyboard "on"\n\tOption "XkbLayout" "%s"\n\tOption "XkbOptions" "%s"\nEndSection\n' \
	"$XKB" "$XKB_OPTIONS" > /etc/X11/xorg.conf.d/00-keyboard.conf
mkdir -p /etc/xdg
printf '[Layout]\nLayoutList=%s\nOptions=%s\nResetOldOptions=true\nUse=true\n' "$XKB" "$XKB_OPTIONS" > /etc/xdg/kxkbrc
SOURCES=$(echo "$XKB" | tr ',' '\n' | sed "s/.*/('xkb', '&')/" | paste -sd, -)
printf "[org/gnome/desktop/input-sources]\nsources=[%s]\n" "$SOURCES" > /etc/dconf/db/local.d/00-gts7xl-keyboard
systemctl disable systemd-networkd sshd 2>/dev/null || true
systemctl mask alsa-restore alsa-state
# /etc/resolv.conf points at systemd-resolved, and NetworkManager feeds it
systemctl enable systemd-resolved
systemctl enable NetworkManager "$DM" bluetooth systemd-timesyncd \
  gts7xl-firstboot gts7xl-hw gts7xl-bt-addr gts7xl-charge-control gts7xl-charge-log gts7xl-early-log gts7xl-webcam gts7xl-gnss gts7xl-power gts7xl-cover-touch gts7xl-rtc-offset gts7xl-rtc-offset-save.path tuned tuned-ppd \
  $([ -e /etc/systemd/system/gts7xl-sensord-setup.service ] && echo gts7xl-sensord-setup)
systemctl --global enable gts7xl-audio-sleep
systemctl enable gts7xl-wifi-roam
# USB Gadgets: built into the overlay by the kernel job (installer), not by the image job
if [ -e /etc/systemd/system/gts7xl-gadgetd.service ]; then systemctl enable gts7xl-gadgetd
else echo "USB Gadgets not in this overlay"; fi
systemctl set-default graphical.target
sed -i 's/^load-module module-suspend-on-idle/#&/' /etc/pulse/default.pa
sed -i 's/^#\?AutoEnable=.*/AutoEnable=true/' /etc/bluetooth/main.conf
mkdir -p /etc/udev/rules.d; ln -sf /dev/null /etc/udev/rules.d/90-alsa-restore.rules
cp -a /etc/skel/.local "/home/$NEW_USER/"
chown -R "$NEW_USER:$NEW_USER" "/home/$NEW_USER"
dconf update
if [ -f /tmp/linux-gts7xl.pkg.tar.gz ]; then
	# Inside a chroot the hook leaves the boot partition alone (the running image is this build's)
	GTS7XL_NO_BOOT_WRITE=1 pacman -U --noconfirm /tmp/linux-gts7xl.pkg.tar.gz
	rm -f /tmp/linux-gts7xl.pkg.tar.gz
fi
for k in /usr/lib/modules/*/; do depmod -a "$(basename "$k")"; done
# Snapshots on btrfs: one before and after each pacman run (snap-pac), the last
# 10 kept; rescue mode (Vol Up at power on) rolls back to any of them
if [ "$(findmnt -no FSTYPE / 2>/dev/null)" = btrfs ]; then
	pacman -S --noconfirm --needed snapper snap-pac
	mkdir -p /etc/snapper/configs
	sed -e 's/^ALLOW_GROUPS=.*/ALLOW_GROUPS="wheel"/' -e 's/^SYNC_ACL=.*/SYNC_ACL="yes"/' \
		-e 's/^TIMELINE_CREATE=.*/TIMELINE_CREATE="no"/' -e 's/^NUMBER_LIMIT=.*/NUMBER_LIMIT="10"/' \
		-e 's/^NUMBER_LIMIT_IMPORTANT=.*/NUMBER_LIMIT_IMPORTANT="5"/' \
		/usr/share/snapper/config-templates/default > /etc/snapper/configs/root
	mkdir -p /etc/conf.d; echo 'SNAPPER_CONFIGS="root"' > /etc/conf.d/snapper
	systemctl enable snapper-cleanup.timer
fi
