# Android-only kernel patches

Hacks the Android build needs and the Linux image must not carry: SELinux forced
permissive from the bootloader, PID 1 keeping its old fs_struct, the bootloader's
androidboot.serialno, and power key wake reporting for Android. CI builds Linux
from `linux-patches/*.patch` only; apply these on top for an Android kernel
(`git am linux-patches/*.patch linux-patches/android/*.patch`).
