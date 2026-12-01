#!/bin/sh
# Bring up the fingerprint chroot: read-only firmware and efs, writable state.
R=/home/jey/fp/root
mountpoint -q $R/vendor/firmware_mnt || mount -o ro $(readlink -f /dev/disk/by-partlabel/apnhlos) $R/vendor/firmware_mnt
mountpoint -q $R/efs || mount -t ext4 -o ro,noload $(readlink -f /dev/disk/by-partlabel/sec_efs) $R/efs
for d in dev proc sys; do mountpoint -q $R/$d || mount --rbind /$d $R/$d; done
mkdir -p /var/lib/gts7xl-fp/biometrics /run/gts7xl-fp
mountpoint -q $R/data/vendor/biometrics || mount --bind /var/lib/gts7xl-fp/biometrics $R/data/vendor/biometrics
mountpoint -q $R/run/gts7xl-fp || mount --bind /run/gts7xl-fp $R/run/gts7xl-fp
modprobe qcomtee; modprobe samsung-gw9558-tz
pkill -x fpqsee; sleep 0.5
FPQSEE_DUMP=1 /home/jey/fp/fpqsee /run/gts7xl-fp/qseecom.sock $R/vendor/firmware_mnt/image > /run/gts7xl-fp/fpqsee.log 2>&1 &
sleep 1
