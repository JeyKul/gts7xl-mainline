#!/bin/sh
# A small /sys for the fingerprint chroot: the real fingerprint device and battery,
# plus the Samsung panel identity the stack reads (/sys/class/lcd/panel), from the
# bootloader's lcd_id (0x80141A) in stock's sysfs format.
R=/home/jey/fp/root
mountpoint -q $R/sys && umount -l $R/sys
mount -t tmpfs -o mode=755 fpsys $R/sys
mkdir -p $R/sys/class/fingerprint/fingerprint $R/sys/class/power_supply/battery $R/sys/class/lcd/panel $R/sys/power $R/sys/devices
mount --bind "$(readlink -f /sys/class/fingerprint/fingerprint)" $R/sys/class/fingerprint/fingerprint
mount --bind "$(readlink -f /sys/class/power_supply/max170xx_battery)" $R/sys/class/power_supply/battery
id=$(tr '\0' ' ' < /proc/device-tree/chosen/bootargs | grep -o 'lcd_id=0x[0-9A-Fa-f]*' | cut -d= -f2)
id=${id:-0x80141A}
printf 'SDC_%06x\n' $id > $R/sys/class/lcd/panel/lcd_type
printf '%02x %02x %02x\n' $(( (id >> 16) & 255 )) $(( (id >> 8) & 255 )) $(( id & 255 )) > $R/sys/class/lcd/panel/window_type
cat $R/sys/class/lcd/panel/lcd_type $R/sys/class/lcd/panel/window_type
