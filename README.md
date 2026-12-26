# Galaxy Tab S7+ Wi-Fi (SM-T970, gts7xlwifi) mainline Linux

Linux v7.4 (rc5) and Arch Linux ARM on the Snapdragon 865 Tab S7+, booted directly from the Samsung bootloader (v1 boot image, gzip kernel, appended DTB).

<p align="center"><a href="https://jeykul.github.io/gts7xl-mainline/"><img alt="progress" src="https://img.shields.io/badge/dynamic/json?url=https://jeykul.github.io/gts7xl-mainline/progress.json&query=%24.score&suffix=%25&label=progress&color=2ea043&style=for-the-badge"> <img alt="usability" src="https://img.shields.io/badge/dynamic/json?url=https://jeykul.github.io/gts7xl-mainline/progress.json&query=%24.usability&label=usability&color=d4a72c&style=for-the-badge"></a><br><b><a href="https://jeykul.github.io/gts7xl-mainline/">📊 Live progress page</a></b></p>

**Android:** AOSP 17 on the same kernel, with a TWRP-flashable zip. Install and build steps are in [android/README.md](android/README.md).

Experimental. It's Linux or Android, not both: installing replaces `boot` and `dtbo` and erases `userdata`, so back up every partition first.

## Status

Key: ✅ working, 🟡 partial, ❌ not working, ⬜ not started or not tested.

### Core

| Hardware | State | Notes |
|---|---|---|
| SoC: Snapdragon 865 (SM8250), CPU cores | ✅ | No CPU frequency work confirmed |
| RAM | ✅ | Reserved memory follows the stock map |
| Storage: UFS | ✅ | Booting and running from `userdata` |
| microSD slot | ✅ | UHS-I SDR104 (sdhc_2, card detect on gpio77) |
| Suspend | 🟡 | s2idle: power key, timer and cover wake work; touchscreen off while the cover is closed. The apps side now releases every RPMh vote (0075-0078) `gts7xl-sleep` takes Wi-Fi's PCIe down and pauses the sensor streams, `gts7xl-audio-sleep` (user service, logind delay lock) pauses audio. Drain about 210 -> 120 mA (fuel gauge, 5 min). AOSS/DDR sleep not reached yet, see `docs/suspend-drain.md` |
| Thermal sensors and throttling | ✅ | 24 SoC zones plus `batt-thermal`, `chg-thermal`, `blkt-thermal` (blkt through Samsung's table), `skin-msm-thermal` (next to the SoC, not the skin); the fuel gauge reports batt_thm (was a fixed 25 C), so the skin limiter works. CPU cooling engages at the 90 C trip (`gts7xl-thermal-check --emulate`); 10 min of all-core + GPU load levels off at 85.6 C, under the trip: the SoC's hardware limiter (LMh) holds the cores at about 85 C. The skin limiter stays on batt_thm, the only sensor at the back; blkt follows the charger |
| Real-time clock | ✅ | PMIC RTC is read-only, so `gts7xl-rtc-offset` keeps an offset on top of it like Android: saved after each NTP sync, applied 4.5 s into boot, before Wi-Fi |
| Hardware buttons: power, volume | ✅ | Emergency reboot combo works |
| Vibration motor | ✅ | `regulator-haptic`, buzz confirmed |

### Display and input

| Hardware | State | Notes |
|---|---|---|
| Display: 2800x1752 AMOLED, S6TUUM3 | ✅ | Native DSC command mode driver; GNOME runs it at 120Hz (Mutter: 2800x1752@120 current, 2026-12-25), 60Hz available |
| Backlight, brightness | ✅ | 0% kept readable (`min_brightness`), automatic brightness from the light sensor |
| Touchscreen | ✅ | Multitouch, 10 fingers (measured 2026-12-25) |
| S Pen digitizer | ✅ | Position, pressure, hover, tilt (±63, about degrees; Linux sign convention) and side button confirmed; range fitted with `gts7xl-pen-calibrate` (3x3 targets, writes a udev hwdb entry); a few px of non-linear error at the bottom edge |
| S Pen Bluetooth remote | ✅ | Built-in pen: charges on the rear (dock detection + charge commands, 0099), pairs by itself while docked (digitizer reset, pen-initiated pairing, as the Tab S9 Ultra mainline port does), button, air gestures and pointer mode through [Galaxy Companion](https://github.com/agcarbajo/galaxy-companion) (GNOME and KDE apps) |
| Fingerprint reader (under display) | ✅ | Through fprintd (2026-12-25): enroll in Galaxy Companion or GNOME Settings, GNOME and KDE Plasma (lock screen included), sudo and polkit by fingerprint. Samsung's stock HAL and TA (securefp, legacy QSEECOM from a pre-bridged region) behind `gts7xl-fpbridge`, libfprint driver `gts7xl`, GNOME Shell extension `fpspot@gts7xl` lights the sensor above the charging port. Shipped as kernel patches 0114-0117 and the [gts7xl] packages `gts7xl-fingerprint`, `libfprint-gts7xl`, `fprintd-gts7xl`; Samsung's HAL comes from the stock firmware (`gts7xl-fp-extract`), see `docs/fingerprint.md` |
| Pogo keyboard | ✅ | Recovers by itself after trackpad use; tablet mode switch on detach, see [docs/keyboard-cover.md](docs/keyboard-cover.md) |
| Pogo trackpad | ✅ | Works without stalls as of 2026-11-07 (first seen after the PMIC interrupt pin fix, 0051; cause not confirmed) |

### Graphics and DSPs

| Hardware | State | Notes |
|---|---|---|
| GPU: Adreno 650 | ✅ | OpenGL and Vulkan (Turnip; `vkcube` runs well). `vulkaninfo` aborts in its VK_KHR_display check, apps are fine |
| Video decode and encode (Venus) | ✅ | `qcom_iris` driver, firmware copied from apnhlos at first boot. Decode H.264, HEVC, VP9; encode H.264, HEVC (GStreamer `v4l2h264dec` etc., mpv `--hwdec=v4l2m2m-copy`). 720p H.264 decodes at about 550 fps |
| Audio DSP (ADSP) | ✅ | |
| Compute DSP (CDSP) | ✅ | Boots with the tablet's own firmware; FastRPC sessions attach on `/dev/fastrpc-cdsp`. Nothing on the desktop uses it yet |
| Sensor DSP (SLPI) | ✅ | Booted with the tablet's own firmware, served by `gts7xl-sensord`, see [docs/sensors.md](docs/sensors.md) |

### Audio

| Hardware | State | Notes |
|---|---|---|
| 4 speakers, CS35L41 amps | ✅ | 4.0, protection firmware and factory calibration loaded; stock gain, software limiter in front |
| Microphones | ✅ | Both mics as the stereo Pulse source `mic`: left main (DMIC1), right sub (DMIC3), VA macro (0098) |
| USB-C headphones | ✅ | Digital USB-C adapters and headsets (USB Audio class) play; PulseAudio switches to them on plug-in (tested with a CX31993 DAC, 2026-11-08). Passive analog adapters untested |

### Connectivity

| Hardware | State | Notes |
|---|---|---|
| Wi-Fi: QCA6390 | ✅ | |
| Bluetooth: QCA6390 | ✅ | Audio to a speaker works; LE, RFCOMM, BNEP, HID (uhid for BLE input) built in 7.4 config; address set again whenever the controller registers |
| GPS | ✅ | BCM47531 through Broadcom's gpsd in a small Android root built from the tablet's own partitions (`gts7xl-gnss-extract`). `gts7xl-gnss` serves NMEA to GeoClue and powers the chip only while something reads it. First fix in 39 s by a window. Waits for an agent in KDE: the GeoClue demo agent autostarts |
| Power profiles | ✅ | KDE/GNOME switch through tuned-ppd. `gts7xl-power`: Power Save caps clocks; all profiles step big/prime cores and GPU down when the back (battery thermistor) passes 39/41/46 C; Performance throttles last. Kernel SoC limits unchanged |
| Charging thermal throttling | ✅ | `gts7xl-charge-control`: ramps down from 38 C battery / 60 C charger, stops at 50 / 80 C (Samsung's limits) |
| Waydroid | ✅ | binder via binderfs, PSI, nftables NAT, and what Android's netd needs (policy routing, legacy iptables tables): apps and internet at full speed |
| USB gadget (serial, network) | ✅ | |
| USB host | ✅ | USB 2.0, automatic roles through the MAX77705 Type-C driver (`max77705_usbc`): OTG VBUS for sticks, hubs and headsets, a charger on a hub charges and keeps host. Tray applet "USB-C" picks the gadget mode. See `docs/usbc-dp-research.md` |
| DisplayPort over USB-C | 🟡 | HDMI through a USB-C hub: picture up to 4K60 (2 lanes, pin D) and audio ("HDMI" output), automatic on plug-in, both plug orientations. USB 3 next to DP and as gadget to a PC at 5 Gbps (0110, 0113: hub at SuperSpeed Plus, USB 3 network adapter at 5 Gbps). Also without the hub's charger, the tablet powering it (0111). Some hubs need a power cycle after a replug. See `docs/usbc-dp-research.md` |
| USB gadget to a computer | ✅ | "USB Gadgets" app: serial, network, disk/ISO (CD-ROM), S Pen as pen tablet, Book Cover keyboard/touchpad, sound card (speakers + mics), MIDI, extra monitor for a Linux PC (GUD). 5 Gbit/s |

### Power

| Hardware | State | Notes |
|---|---|---|
| Battery, fuel gauge: MAX77705 | ✅ | |
| Charging: MAX77705 | ✅ | 900mA without USB-PD |
| Fast charging | ✅ | Direct charging (PCA9468 2:1 fed by USB PD PPS), kernel driver `pca9468_charger` (0096, 0097, 0101): starts by itself on a PPS charger below 4.20 V, ~4 A / ~17 W into the battery (UGREEN 100 W, 66 → 74 % in 10 min), holds 4.30 V by lowering the PPS voltage, then hands over to the MAX77705 at the top-off current. Without PPS: 9 V USB-PD; `gts7xl-charge-control` keeps the thermal limits |
| Charging while off | ✅ | A cable on the powered-off tablet starts charger mode (`androidboot.mode=charger`): stage 1 shows charge, current and temperature, keeps the thermal limits, screen off after 15 s; hold power 1.5 s to start the system, unplugging powers off |

### Sensors

| Hardware | State | Notes |
|---|---|---|
| Accelerometer, auto-rotate | ✅ | LSM6DSO on the sensor DSP, through iio-sensor-proxy |
| Gyroscope | ✅ | DSP stream into `ssc-motion-bridge` (IIO `ssc-gyro`, rad/s) through `gts7xl-sensord-motion@gyro` |
| Magnetometer | ✅ | AK0991x into `ssc-magn` (gauss), hard-iron bias from the DSP's `mag_cal` (`gts7xl-sensord --cal`): learns from a few figure-8s, persists in the registry; calibrated field ~0.53 G. Compass heading (DSP rotation vector) reaches iio-sensor-proxy |
| Ambient light, auto-brightness | ✅ | VEML3328 through `ssc-light-bridge` and iio-sensor-proxy; second light sensor and RGB missing |
| Hall sensor (cover) | ✅ | The Book Cover Keyboard reports closed/open over pogo: closing sleeps, opening wakes. `gpio157` (stock flip-cover hall) never reacts to it and is unused |

### Cameras

| Hardware | State | Notes |
|---|---|---|
| Rear: 13 MP wide | ✅ | Preview through libcamera with contrast autofocus; photos from raw frames (`gts7xl-still`): own exposure up to 1/4 s, 2x2 blocks to 2064x1548 PNG, grey-world white balance. Light button for the LED |
| Rear: 5 MP ultrawide | ✅ | Same path, 1288x966 PNG photos |
| Front: 8 MP | ✅ | Same path, 1632x1224 PNG photos, mirrored like a selfie camera; long exposures blur in dim light |
| Flash LED | ✅ | `Flashlight` app, up to 100mA |

## Installing

Every build is a prerelease under [Releases](https://github.com/JeyKul/gts7xl-mainline/releases), named `installer-<run>`. Requires an unlocked bootloader and TWRP. This erases all data on the tablet. So far this was tested on one tablet with a locally served installer; the published build has not been tested end to end.

1. In TWRP: Wipe, Format Data, then reboot to recovery. `ext4` is the tested filesystem.
2. Flash `gts7xlwifi-arch-twrp.zip` for the complete system, or write `gts7xlwifi-boot.img` to `boot` to get only the installer. With the image alone, zero `boot` first, blank the first 4KB of `dtbo` and clear byte 0 of `param`; the zip does this for you.
3. Reboot to system.

The boot image contains a small installer, which needs Wi-Fi. It starts when no system is found, and when volume up is held at power on. It joins Wi-Fi, downloads the rest into RAM, and installs Arch with the desktop you choose: GNOME, KDE or KDE Mobile. KDE Mobile runs but is laggy. A `Reinstall` app on the desktop returns to it.

The zip contains GNOME. Log in as `user`, password `user`, and change the password. The first boot copies firmware and calibration from this tablet's own partitions. Log: `/var/log/gts7xl-firstboot.log`.

`gts7xlwifi-boot-odin.tar.md5` holds only `boot` and a blank `dtbo`, for going back to the kernel from download mode without reinstalling. Not tested yet.

Android: restore `boot`, `dtbo` and `cache` from your backup, then format `userdata`.

## Optional kernel modules

Extra drivers live in a small pacman repo instead of the system, for example:

    sudo pacman -Sy hid-apple hid-magicmouse

To add one, set its option to `=m` in `config/gts7xl_defconfig` and add a line to `modules-repo/packages.txt`. The next build publishes it. Packages match the kernel of the same build, so update the kernel and packages together.

## Firmware and legal notice

The installer downloads GPU, audio DSP and amplifier firmware from the `Installer` release of this repository, and first boot falls back to the tablet's own `apnhlos` and `vendor` partitions. Those firmware files belong to Samsung and Qualcomm, are not covered by this project's license, and are not relicensed by being hosted here. Speaker calibration and the Bluetooth address are specific to each tablet and always come from that tablet.

## Emergency reboot

Press Power + Vol Up + Vol Down together, release all: reboots to recovery.

## Layout

- `linux-patches/`: apply to Linux v7.4-rc5 (the v7.3 series is in git history)
- `config/gts7xl_defconfig`: full kernel configuration
- `.github/workflows/build.yml`: manual build of everything, published as a prerelease
- `rootfs/`: Arch setup, tablet support files, the installer (`stage1`, `stage2`) and packaging
- `docs/display.md`: what the native display needs, brightness
- `docs/sensors.md`: sensor DSP stack, power rails, rotation and light, troubleshooting
- `docs/keyboard-cover.md`: keyboard, trackpad stalls, tablet mode
- `docs/usbc-dp-research.md`: USB-C host and DisplayPort plan, MAX77705 CCIC protocol, safety rules, test results
- `docs/fingerprint.md`: what the Android fingerprint stack does (Goodix GW9558 behind TrustZone) and what a Linux port needs
- `initramfs/init`: first code to run, picks the system or the installer
- `kmod/`: panel register tool used for display research
- `sensord/`: sensor DSP file service and client; accelerometer and light into iio-sensor-proxy
- `modules-repo/`: list of optional module packages
- `tools/`: serial shell helper, USB deploy, test programs
- `uefi/`: earlier Mu-Silicium attempt, not used; copy over a Mu-Silicium checkout. It needs blobs and a dump of your own device tree, which aren't published because they contain device identifiers

## Findings

- Samsung's bootloader falls back to download mode when it rejects an image.
- `boot` must be zeroed before writing, and the first 4KB of `dtbo` blanked.
- Entering TWRP with the keys sets byte 0 of `param` to 02, and it must be cleared to boot normally.
- The framebuffer is 2800x1752.
- `max77705` routes the USB data lines; without command `0x06 0x09` the host needs a replug.

## Keyboard notes

The trackpad used to drop its connection line (gpio43) about once a second; it has worked without stalls since 2026-11-07, after the PMIC interrupt pin fix (0051). This project never writes firmware to the keyboard.

## Help wanted

Problems we are stuck on and can't work out ourselves: [HELP.md](HELP.md). Ideas and PRs welcome.

## Credits

This port stands on other people's work:

- **[Linux](https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git)** and its Qualcomm (SM8250, msm, interconnect, remoteproc, audio) maintainers and contributors: the base of everything here.
- **[aaronsb/sm-x800-linux](https://github.com/aaronsb/sm-x800-linux)**: the Galaxy Tab S8+ mainline port. Our `max77705_usbc` Type-C/PD driver started from its MAX77705 driver.
- **Samsung's GPL kernel source for the SM-T970** ([shezik/samsung-kernel-T970XXS7DXH1](https://github.com/shezik/samsung-kernel-T970XXS7DXH1)) and **[LineageOS android_kernel_samsung_sm8250](https://github.com/LineageOS/android_kernel_samsung_sm8250)**: device trees, voltages, panel sequences and the protocols behind the touchscreen, S Pen, pogo keyboard, amplifier and USB-C drivers.
- **[agcarbajo/postmarketos-galaxy-tab-s9-ultra](https://github.com/agcarbajo/postmarketos-galaxy-tab-s9-ultra)**: the Tab S9 Ultra port; its built-in display stack showed the way to a clean boot handoff.
- **[portare-ch/portareos](https://github.com/portare-ch/portareos)** (with Armada's SM8550 sleep fixes): their suspend investigation guides our deep-sleep work.
- **[v4l2loopback](https://github.com/v4l2loopback/v4l2loopback)**: the webcam device behind `gts7xl-webcam`.
- **[linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git)**: GPU, Wi-Fi and Bluetooth firmware. Other firmware comes from the tablet's own partitions at runtime, except the Android port's speaker blobs below.
- **Samsung and Cirrus Logic**: the sensor DSP configs (`proprietary/etc/sensors`, Samsung/Qualcomm) and the CS35L41 speaker protection firmware in `android/device/samsung/gts7xlwifi/proprietary/` come from Samsung's stock SM-T970 firmware (Cirrus Logic's amplifier DSP code), redistributed unmodified. Speaker calibration is not shipped: each tablet's own values are read from its `sec_efs` at boot.
- **[LineageOS](https://lineageos.org)** mainline device work (android_device_mainline_*, android_kernel_mainline_configs, external/mesa) and **[Linaro](https://www.linaro.org)**'s drm_hwcomposer/minigbm device setup: the base of the Android port in `android/`.
- **[Mu-Silicium](https://github.com/Project-Silicium/Mu-Silicium)**: base of the early UEFI attempt in `uefi/`.
- **[Arch Linux ARM](https://archlinuxarm.org)** and **[Alpine Linux](https://alpinelinux.org)**: the installed system and the installer.
- **Claudius** (claudiusthebot): the RTC offset, thermal zones and throttling, and the gyroscope, magnetometer and compass bridge.
- **[agcarbajo/ubuntu-galaxy-tab-s9-ultra](https://github.com/agcarbajo/ubuntu-galaxy-tab-s9-ultra)** (Tab S9 Ultra mainline port): the S Pen pairing flow (pen-initiated pairing after a digitizer reset) and the rear garage charge sequence.
- **AI assistance**: much of the reverse engineering, driver code and documentation was written together with AI coding assistants (Claude by Anthropic); those commits carry a `Co-Authored-By: Claude` line.

## License and credit

Free to use, change and share; just mention [JeyKul](https://github.com/JeyKul). See [LICENSE](LICENSE) (MIT).

Exceptions: the blobs in `android/device/samsung/gts7xlwifi/proprietary/` belong to Samsung / Cirrus Logic and are not covered by the MIT license. `linux-patches/` and `kmod/` change or build on Linux, so they stay under GPL-2.0. `uefi/` builds on Mu-Silicium and follows its license.
