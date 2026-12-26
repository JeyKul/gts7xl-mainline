#!/bin/sh
# Install Arch onto userdata. Runs in RAM. The UI passes the choices in /tmp/choices.
# Without /dry it formats userdata, which erases everything on it.
set -eu
. /tmp/choices
# Big downloads over Wi-Fi do drop: carry on from where they stopped
get() { curl -fsSL --retry 30 --retry-delay 3 --retry-all-errors --connect-timeout 20 -C - -o "$1" "$2"; }
step() { echo "$1" > /tmp/step; echo "installer: $1" > /dev/kmsg; }
pct() { echo "$1" > /tmp/percent; }

# Show a file growing towards an expected size as part of overall progress
watch_size() { # file expected_bytes from to
	while :; do
		h=$(stat -c %s "$1" 2>/dev/null || echo 0)
		[ "$2" -gt 0 ] && pct $(( $3 + ($4 - $3) * (h / 1048576) / ($2 / 1048576 + 1) ))
		sleep 1
	done
}
fail() { trap - EXIT; echo "FAILED: $1" > /tmp/step; echo "installer failed: $1" > /dev/kmsg; kill $(jobs -p) 2>/dev/null; exit 1; }
trap 'fail "step did not finish, see /tmp/install.log"' EXIT

A=/target
mkdir -p $A
if [ -e /dry ]; then
	step "Test mode: installing to RAM, data is not touched"
	mount -t tmpfs -o size=6G tmpfs $A
else
	step "Formatting data"
	# Never format on a guess: the kernel must call this partition userdata
	D=
	for u in /sys/class/block/*/uevent; do
		if grep -qx 'PARTNAME=userdata' "$u"; then
			D=/dev/$(basename "$(dirname "$u")")
		fi
	done
	[ -n "$D" ] && [ -b "$D" ] || fail "userdata partition not found"
	# Rescue mode may still hold the old system open
	for m in /target/var/cache/pacman/pkg /target/var/log /target/.snapshots /target/home /target /target-top; do
		umount $m 2>/dev/null || true
	done
	[ -e /dev/mapper/userdata ] && { cryptsetup close userdata || fail "old encrypted data still in use"; }
	if [ "${ENCRYPT:-0}" = 1 ]; then
		step "Encrypting data"
		# AES-XTS runs on the CPU's crypto extensions. Argon2id capped at 512 MB so
		# stage 1 unlocks in a few seconds. The login password opens it.
		printf %s "$NEW_PASS" | cryptsetup luksFormat -q --type luks2 --label userdata \
			--subsystem "kbd=${KBD_ID:-us}" --cipher aes-xts-plain64 --key-size 512 \
			--pbkdf argon2id --pbkdf-memory 524288 --iter-time 2000 --key-file - "$D" ||
			fail "could not encrypt data"
		printf %s "$NEW_PASS" | cryptsetup open --allow-discards --key-file - "$D" userdata ||
			fail "could not open encrypted data"
		D=/dev/mapper/userdata
	fi
	step "Formatting data"
	# Default features only: no-holes and free-space-tree, which older kernels read too
	mkfs.btrfs -f -q -L userdata "$D" || fail "could not format data"
	# Root, home, snapshots, logs and the package cache apart, so a rollback keeps
	# home and logs, and snapshots skip downloads
	T=/target-top
	mkdir -p $T
	# Options count for the whole filesystem and the first mount sets them
	# No compress=: writes into preallocated (fallocate) extents with zstd
	# compression hard-freeze the tablet on 7.4 (Firefox preallocates downloads)
	O=rw,noatime,discard=async
	mount -t btrfs -o $O "$D" $T
	for s in @ @home @snapshots @log @pkg; do btrfs -q subvolume create $T/$s; done
	mount -t btrfs -o $O,subvol=@ "$D" $A
	mkdir -p $A/home $A/.snapshots $A/var/log $A/var/cache/pacman/pkg
	mount -t btrfs -o $O,subvol=@home "$D" $A/home
	mount -t btrfs -o $O,subvol=@snapshots "$D" $A/.snapshots
	mount -t btrfs -o $O,subvol=@log "$D" $A/var/log
	mount -t btrfs -o $O,subvol=@pkg "$D" $A/var/cache/pacman/pkg
	chmod 750 $A/.snapshots
fi

U=http://os.archlinuxarm.org/os
iw dev wlan0 set power_save off 2>/dev/null || true
pct 2
step "Downloading Arch Linux ARM"
cd /tmp
rm -f arch.tar.gz.md5
get arch.tar.gz.md5 $U/ArchLinuxARM-aarch64-latest.tar.gz.md5
LEN=$(curl -fsSLI $U/ArchLinuxARM-aarch64-latest.tar.gz | tr -d '\r' | awk 'tolower($1)=="content-length:" {v=$2} END {print v+0}')
watch_size ArchLinuxARM-aarch64-latest.tar.gz "$LEN" 2 30 &
W=$!
get ArchLinuxARM-aarch64-latest.tar.gz $U/ArchLinuxARM-aarch64-latest.tar.gz || { kill $W 2>/dev/null; fail "download failed, check Wi-Fi and reboot to retry"; }
kill $W 2>/dev/null || true
pct 30
step "Checking the download"
md5sum -c arch.tar.gz.md5 >/dev/null || fail "download is damaged"
pct 31
step "Unpacking Arch Linux"
bsdtar -xpf ArchLinuxARM-aarch64-latest.tar.gz -C $A
rm -f ArchLinuxARM-aarch64-latest.tar.gz

pct 42
step "Adding tablet support"
# The project's firmware archive, while there is a network. First boot falls back to
# the tablet's own partitions for anything that isn't here.
FW=https://github.com/JeyKul/gts7xl-mainline/releases/download/Installer/tabs7p.tar
FWSUM=a23600ef20e314ecceef0bc605bffedcea07658bb09f6044f0b6a3c8e3047267
rm -f /tmp/fw.tar
if get /tmp/fw.tar "$FW" && [ "$(sha256sum /tmp/fw.tar | cut -d' ' -f1)" = "$FWSUM" ]; then
	mkdir -p /tmp/fw $A/usr/lib/firmware/qcom/sm8250/gts7xl $A/usr/lib/firmware/cirrus
	tar -xf /tmp/fw.tar -C /tmp/fw
	for f in /tmp/fw/files/image/adsp.*; do
		b=${f##*/}; [ "$b" = adsp.mdt ] && b=adsp.mbn
		cp "$f" "$A/usr/lib/firmware/qcom/sm8250/gts7xl/$b"
	done
	for f in /tmp/fw/files/image/a650_zap.*; do
		b=${f##*/}; [ "$b" = a650_zap.mdt ] && b=a650_zap.mbn
		cp "$f" "$A/usr/lib/firmware/qcom/sm8250/$b"
	done
	cp /tmp/fw/files/firmware/cs35l40-spk-dsp1-spk-prot.wmfw $A/usr/lib/firmware/cirrus/cs35l41-dsp1-spk-prot.wmfw
	cp /tmp/fw/files/firmware/cs35l40-spk-dsp1-spk-prot.bin $A/usr/lib/firmware/cirrus/cs35l41-dsp1-spk-prot.bin
	rm -rf /tmp/fw /tmp/fw.tar
else
	echo "firmware archive unavailable, first boot uses the tablet's partitions"
	rm -f /tmp/fw.tar
fi
cp -a /gts7xl/overlay/. $A/
# A copy of the overlay root also sets the owner of / and system folders
(cd /gts7xl/overlay && find . -print0) | (cd $A && xargs -0 chown -h 0:0)
# Directory modes come from the build checkout's umask (775 with 002): only root writes system folders
(cd /gts7xl/overlay && find . -type d -print0) | (cd $A && xargs -0 chmod go-w)
mkdir -p $A/usr/lib/firmware
cp -a /gts7xl/firmware/. $A/usr/lib/firmware/
chmod 755 $A/usr/local/sbin/* $A/usr/local/bin/* $A/usr/lib/systemd/system-sleep/*
# The kernel as a package, so pacman updates it later (arch-setup.sh installs it).
# CI kernels are 7.4.0-gts7xl-<run> or 7.4.0-rc5-gts7xl-<run>, packaged as
# linux-gts7xl 7.4.0.<run>-1 or 7.4.0rc5.<run>-1 (tools/module-repo.py version_of).
K=$(uname -r)
case "$K" in
*-rc*-gts7xl-*) R=${K#*-}; KV="${K%%-*}${R%%-*}.${K##*-}-1" ;;
*-gts7xl-*) KV="${K%%-*}.${K##*-}-1" ;;
*) KV= ;;
esac
if [ -n "$KV" ] && curl -fsSL -o $A/tmp/linux-gts7xl.pkg.tar.gz \
	"https://github.com/JeyKul/gts7xl-mainline/releases/download/modules/linux-gts7xl-$KV-aarch64.pkg.tar.gz"; then
	echo "kernel package linux-gts7xl $KV"
else
	rm -f $A/tmp/linux-gts7xl.pkg.tar.gz
	tar -xzf /gts7xl/modules.tar.gz -C $A/usr
fi
if [ ! -e /dry ]; then
	# The initramfs mounts / itself; systemd mounts the rest by this table
	# busybox blkid has no -s/-o; PARTUUID never matches the leading space
	ID=$(blkid "$D" | sed -n 's/.* UUID="\([^"]*\)".*/\1/p')
	[ -n "$ID" ] || fail "no filesystem UUID"
	{
		echo "# <device> <dir> <type> <options> <dump> <fsck>"
		for m in "@ /" "@home /home" "@snapshots /.snapshots" "@log /var/log" "@pkg /var/cache/pacman/pkg"; do
			set -- $m
			echo "UUID=$ID $2 btrfs $O,subvol=$1 0 0"
		done
	} > $A/etc/fstab
fi
sed -i 's/^CheckSpace/#CheckSpace/' $A/etc/pacman.conf
sed -i 's/^#\?ParallelDownloads.*/ParallelDownloads = 12/' $A/etc/pacman.conf
grep -q '^DisableSandbox' $A/etc/pacman.conf || sed -i '/^\[options\]/a DisableSandbox' $A/etc/pacman.conf
sed -i 's|^#\?NoExtract *=.*|NoExtract = usr/lib/firmware/cirrus/cs35l41-dsp1-spk-prot.*|' $A/etc/pacman.conf
rm -f $A/etc/resolv.conf; cp /etc/resolv.conf $A/etc/resolv.conf
for d in proc sys dev; do mount --bind /$d $A/$d; done
cp /gts7xl/arch-setup.sh $A/tmp/arch-setup.sh
[ -d /gts7xl/sensord ] && cp -a /gts7xl/sensord $A/tmp/gts7xl-sensord-src
umask 077
grep -E '^(DESKTOP|LOCALE|XKB|KEYMAP|NEW_USER|NEW_PASS)=' /tmp/choices > $A/tmp/gts7xl-user
umask 022
sed -i '/^NEW_PASS/d' /tmp/choices

step "Downloading and installing $DESKTOP"
pct 45
# Packages run from 45% to 97%: downloading is measured by the cache, installing by pacman's count
(
	while :; do
		L=$(tr '\r' '\n' < /tmp/install.log 2>/dev/null | grep -E '^\( *[0-9]+/[0-9]+\) installing' | tail -1 | sed -E 's/^\( *([0-9]+)\/([0-9]+)\).*/\1 \2/')
		if [ -n "$L" ]; then
			set -- $L
			pct $(( 75 + 22 * $1 / $2 ))
			echo "Installing packages: $1 of $2" > /tmp/step
		else
			T=$(tr '\r' '\n' < /tmp/install.log 2>/dev/null | sed -nE 's/^Total Download Size: *([0-9]+).*/\1/p' | tail -1)
			H=$(du -sm $A/var/cache/pacman/pkg 2>/dev/null | cut -f1)
			if [ -n "$T" ] && [ "$T" -gt 0 ]; then
				pct $(( 45 + 30 * ${H:-0} / T ))
				echo "Downloading packages: ${H:-0} of $T MB" > /tmp/step
			fi
		fi
		sleep 1
	done
) &
W=$!
chroot $A /bin/bash /tmp/arch-setup.sh >> /tmp/install.log 2>&1 || { kill $W 2>/dev/null; fail "package setup failed"; }
kill $W 2>/dev/null || true
pct 98
rm -f $A/tmp/arch-setup.sh $A/var/cache/pacman/pkg/* 2>/dev/null || true
# The state rescue mode can always return to
[ -e /dry ] || chroot $A /usr/bin/snapper --no-dbus -c root create -c number -d "Fresh install" --userdata important=yes ||
	echo "no first snapshot"
rm -f $A/etc/resolv.conf
ln -s ../run/systemd/resolve/stub-resolv.conf $A/etc/resolv.conf

# Saved Wi-Fi: back on userdata for the next installer run, and as NetworkManager
# profiles, so the new system joins on its own. SSID and passphrase are hex in the list.
if [ -s /tmp/saved-wifi ]; then
	install -m600 /tmp/saved-wifi $A/.gts7xl-wifi
	bash -s "$A" 3< /tmp/saved-wifi <<'W' || true
d=$1/etc/NetworkManager/system-connections
mkdir -p "$d"; chmod 700 "$d"
unhex() { local h=$1 o=; while [ -n "$h" ]; do o+="\\x${h:0:2}"; h=${h:2}; done; printf '%b' "$o"; }
while read -r sh ph <&3; do
	[ -n "$sh" ] || continue
	ssid=$(unhex "$sh"); psk=$(unhex "$ph")
	bytes=; h=$sh; while [ -n "$h" ]; do bytes+="$((16#${h:0:2}));"; h=${h:2}; done
	name=$(printf %s "$ssid" | tr -c 'A-Za-z0-9._-' '_')
	f=$d/$name.nmconnection
	[ -e "$f" ] && continue
	esc=${psk//\\/\\\\}; [ "${esc:0:1}" = " " ] && esc="\\s${esc:1}"
	{
		printf '[connection]\nid=%s\nuuid=%s\ntype=wifi\n\n' "$name" "$(cat /proc/sys/kernel/random/uuid)"
		printf '[wifi]\nmode=infrastructure\nssid=%s\n\n' "$bytes"
		[ -n "$psk" ] && printf '[wifi-security]\nkey-mgmt=wpa-psk\npsk=%s\n\n' "$esc"
		printf '[ipv4]\nmethod=auto\n\n[ipv6]\nmethod=auto\n'
	} > "$f"
	chmod 600 "$f"
done
W
fi

# Arch key setup leaves gpg-agent running, which keeps /dev busy
chroot $A /usr/bin/gpgconf --homedir /etc/pacman.d/gnupg --kill all 2>/dev/null || true
fuser -k $A/dev 2>/dev/null || true
sleep 1
for d in dev sys proc; do umount $A/$d || umount -l $A/$d; done
sync
[ -e /dry ] && { du -sh $A > /tmp/dry-size; umount $A; }
if [ ! -e /dry ]; then
	# busybox umount has no -R: innermost first
	for m in var/cache/pacman/pkg var/log .snapshots home; do umount $A/$m; done
	umount $A
	umount $T
	[ -e /dev/mapper/userdata ] && cryptsetup close userdata
fi
trap - EXIT
echo done > /tmp/step-done
pct 100
step "Done"
