#!/bin/bash
# SPDX-License-Identifier: MIT
# Build libfprint-gts7xl, fprintd-gts7xl and gts7xl-fingerprint with makepkg in
# an Arch Linux ARM chroot. Run as root on aarch64, or on x86_64 with
# qemu-user-static binfmt (F flag), like rootfs/arch-install.sh.
# Usage: build.sh <ArchLinuxARM-aarch64-latest.tar.gz> <output dir>
# PKG_CACHE=<dir>: reuse downloaded packages; GTS7XL_BUILD: gts7xl-fingerprint's build number
set -euo pipefail

TARBALL=$(realpath "$1"); OUT=$(realpath -m "$2")
REPO=$(realpath "$(dirname "$(realpath "$0")")/../..")
A=$(mktemp -d /var/tmp/gts7xl-fp.XXXXXX)
trap 'for d in build proc sys dev; do umount -l "$A/$d" 2>/dev/null || true; done; rm -rf --one-file-system "$A"' EXIT

bsdtar -xpf "$TARBALL" -C "$A"
mount -t proc proc "$A/proc"
mount --bind /sys "$A/sys"
mount --bind /dev "$A/dev"
rm -f "$A/etc/resolv.conf"; cp -L /etc/resolv.conf "$A/etc/resolv.conf"
sed -i 's/^CheckSpace/#CheckSpace/' "$A/etc/pacman.conf"
grep -q '^DisableSandbox' "$A/etc/pacman.conf" || sed -i '/^\[options\]/a DisableSandbox' "$A/etc/pacman.conf"
[ -n "${PKG_CACHE:-}" ] && mkdir -p "$PKG_CACHE" && cp -a "$PKG_CACHE/." "$A/var/cache/pacman/pkg/"

# The sources the PKGBUILDs use, owned by the build user
mkdir -p "$A/build"
cp -a "$REPO/fingerprint" "$REPO/gnss" "$A/build/"
rm -rf "$A/build/fingerprint/out"

cat > "$A/tmp/build-fp.sh" <<'IN'
set -euo pipefail
pacman-key --init >/dev/null
pacman-key --populate archlinuxarm >/dev/null
# Everything all three need up front: makepkg runs without -s, so it never
# pulls Arch's own libfprint/fprintd in
pacman -Syu --noconfirm --needed base-devel git meson glib2-devel gobject-introspection systemd \
	libgudev libgusb openssl pixman dbus polkit pam python-dbus python-packaging \
	python clang lld wayland wayland-protocols util-linux kmod
useradd -m builder 2>/dev/null || true
chown -R builder: /build
mk() { su builder -c "cd /build/fingerprint/pkg/$1 && PKGEXT=.pkg.tar.gz GTS7XL_BUILD=${GTS7XL_BUILD:-0} makepkg --nocheck --noconfirm -f"; }
mk libfprint-gts7xl
pacman -U --noconfirm /build/fingerprint/pkg/libfprint-gts7xl/libfprint-gts7xl-*.pkg.tar.gz
mk fprintd-gts7xl
pacman -U --noconfirm /build/fingerprint/pkg/fprintd-gts7xl/fprintd-gts7xl-*.pkg.tar.gz
mk gts7xl-fingerprint
IN
GTS7XL_BUILD=${GTS7XL_BUILD:-0} chroot "$A" /usr/bin/env GTS7XL_BUILD="${GTS7XL_BUILD:-0}" /bin/bash /tmp/build-fp.sh
if [ -n "${PKG_CACHE:-}" ]; then
	cp -an "$A/var/cache/pacman/pkg/." "$PKG_CACHE/"
	find "$PKG_CACHE" -type f -atime +30 -delete
fi
chroot "$A" /usr/bin/gpgconf --homedir /etc/pacman.d/gnupg --kill all 2>/dev/null || true
mkdir -p "$OUT"
cp "$A"/build/fingerprint/pkg/*/*.pkg.tar.gz "$OUT/"
rm -f "$OUT"/*-debug-*.pkg.tar.gz
ls -l "$OUT"
