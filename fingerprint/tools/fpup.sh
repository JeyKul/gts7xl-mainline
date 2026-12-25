#!/bin/sh
# Fingerprint chroot on the legacy QSEECOM path: fplegacy serves the HAL's QSEECom calls
R=/home/jey/fp/root
mountpoint -q $R/vendor/firmware_mnt || mount -o ro $(readlink -f /dev/disk/by-partlabel/apnhlos) $R/vendor/firmware_mnt
mountpoint -q $R/efs || mount -t ext4 -o ro,noload $(readlink -f /dev/disk/by-partlabel/sec_efs) $R/efs
# rslave: nothing mounted or unmounted in the chroot may propagate back to the host
for d in dev proc; do mountpoint -q $R/$d || { mount --rbind /$d $R/$d && mount --make-rslave $R/$d; }; done
mkdir -p /var/lib/gts7xl-fp/biometrics /run/gts7xl-fp
mountpoint -q $R/data/vendor/biometrics || mount --bind /var/lib/gts7xl-fp/biometrics $R/data/vendor/biometrics
mountpoint -q $R/run/gts7xl-fp || mount --bind /run/gts7xl-fp $R/run/gts7xl-fp
lsmod | grep -q gts7xl_qsee || modprobe gts7xl-qsee region=1
modprobe -r samsung-gw9558-tz 2>/dev/null; modprobe samsung-gw9558-tz	# boot-time probe races the QUP clocks
pkill -x fplegacy; pkill -x fpqsee; sleep 0.5
FPLEGACY_TRACE=1 setsid /home/jey/fp/fplegacy /run/gts7xl-fp/qseecom.sock $R/vendor/firmware_mnt/image > /run/gts7xl-fp/fplegacy.log 2>&1 < /dev/null &
sleep 1
