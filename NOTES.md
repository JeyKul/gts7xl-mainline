# Notes

Short dated findings, newest first. Status lives in README.md.

## 2026-12-25: multitouch measured

- STM FTS (event3): 10 MT slots, X 0-2799, Y 0-1751, touch major 0-255, pressure 0-63. Live test: 10 simultaneous tracking IDs.

## 2026-12-25 night: USB Gadgets app (gadget/)

- gts7xl-gadgetd (system D-Bus org.gts7xl.Gadget, polkit org.gts7xl.gadget.configure allow_active=yes) owns configfs g1: serial (acm.0), network (ncm.0), disk/CD-ROM (image fd from the caller; read-only unless the fd is rw: the kernel reopens /proc/<pid>/fd/N as root), HID pen/keyboard/mouse forwarders (evdev grab; the Book Cover keyboard is grabbed by Galaxy Companion, so its virtual keyboard is used), UAC2 (PulseAudio sees the gadget card by itself; gts7xl-uac2-bridge loops it to speakers and mic), MIDI, display.
- Display = GUD device on FunctionFS (gadget/gud/gts7xl-gud.c); PC needs the mainline gud driver, VID:PID 1d50:614d. Works (KDE PC: USB-1 2800x1752 scale 2), but KWin sends full frames for a secondary-GPU output (7 MB LZ4 each): fine for drawing, not video. FunctionFS reads in 1 MB chunks (big reads fail). After an xdg unmap a fresh initial commit + configure is needed before attaching (else protocol error 3).
- Leave pen/display modes: pen hovering in the native top-right corner 0.6 s, double click of the side button while hovering, or four fingers held 0.8 s (overlay / viewer call GiveBack). Drawing tablet mode shows a dark overlay with a hint.
- Gotchas: a mount does not trigger systemd path units (the daemon starts the user services itself); GDK/Clutter touch sequences are new wrappers per event (count, don't compare).

## 2026-12-25 night: DP with the tablet powering the hub (0111)

- Cause of "as source the firmware never discovers / mailbox stops answering": mainline max77705_charger's AICL handler loops (lower CHGIN_LIM, msleep, until AICL OK) and never ends without an input, e.g. while boosting OTG VBUS. It runs nested in the MAX77705 top IRQ thread (irq/164-max77705 stuck in D in max77705_aicl_irq), so no MAX77705 interrupt was delivered while sourcing: no APCmdRes (mailbox "timeouts" with the reply sitting in 0x51), no VDM events, no detach. INTB (PM8150L gpio11) stayed low, INTSRC 0x08 pending.
- Fix 0111: break without CHGIN_OK and at limit 0. With it the firmware discovers by itself as source; the driver's existing Modes -> Enter flow does the rest: pin D, USB3 SuperSpeed Plus and HPD with the dock unpowered. Upstream-worthy.
- Also fixes the TODO "input limit sawtooth while the boost runs" and the missing detach interrupt as source.
- Gadget at SuperSpeed (0113 + udev rule): the PS5169 stayed cleared (0x80) for a plain USB partner, so a PC linked at 480M; now TYPEC_STATE_USB on attach (0xc0/0xd0). PC sees cdc_ncm at 5000M. A gadget bound before the redriver is set stays at HS until replug. dwc3 drops its UDC in host mode and configfs does not rebind: rootfs udev rule 66-gts7xl-gadget-rebind.rules binds g1 when the UDC returns.

## 2026-12-25 night: USB 3 works (0110)

- Two stacked causes: sm8250-samsung-common.dtsi forces USB 2 (UTMI pipe clock, no usb3-phy, high-speed); and every USB3 attempt set maximum-speed = "super-speed" like stock, which makes dwc3 (DWC31) write LLUCTL(0xd024) for force-Gen1: outside sm8250.dtsi's 0xcd00 window -> oops in probe at boot (looked like a silent splash hang); with the window enlarged to stock's 0xd93c the access hangs the bus. Without maximum-speed (as RB5) it works: dock hub 05e3:0625 at SuperSpeed Plus Gen 2x1, r8153 at 5 Gbps, DP at the same time.
- Method that finally worked: runtime DT changeset module (research/usb3-hang/usb3ov) + unbind/bind dwc3-qcom-legacy (the bound glue here; dwc3-qcom is the flattened one) with paced dev_info steps, instead of boot kernels. Also research/usb3-hang/qmptest (phy_init on the QMP USB3 phy by hand: works).
- Red herrings: GCC 0xf060 pipe mux (left at PHY source, not the cause; phy-mux patch parked on branch wip-usb3-dec25), QMP power-domain (added anyway, it is the right domain), fw_devlink=permissive (hangs by itself, don't), msleep in typec_switch_set paths (atomic).
- Open: gadget mode to the PC at SS (not tested yet), PS5169 tuning vs Samsung's QMP init table, the earlier sections' DSI hang with DP.

## 2026-12-25 evening: DSI stuck after keyboard detach with DP active (intermittent)

- Once: HDMI dock active, keyboard detached (only SW_TABLET_MODE changes, no SW_LID) -> internal panel black, KDE listed it, external went blue; KWin "Atomic commit failed: EBUSY", dmesg "enc35 frame done timeout", "_dpu_encoder_phys_cmd_wait_for_idle id:35 pp:0 kickoff timeout", "intf1 ctl start interrupt wait failed". Panel comes up (tcon ready) but cmd-mode kickoff never completes; stays dead even with DP disabled, until reboot.
- After reboot not reproducible: DSI off/on and rotation with DP active, and keyboard detach, all fine. Next time: grab dmesg + /sys/kernel/debug/dri/2/state before touching anything.
- USB3 through the dock: cause found: sm8250-samsung-common.dtsi limits usb_1 to USB2 (qcom,select-utmi-as-pipe-clk, dwc3 without usb3-phy, high-speed); QMP usb_init is never called (DBG prints: usb_init_count 0). Both plug orientations fail the same; PS5169 regs and init table match stock.
- (Solved later, see above.) Giving the USB3 PHY back (DT) hangs the boot silently before rootfs (twice; last_kmsg only has XBL/ABL, which exits normally; pstore never holds our console). GCC 0xf060 (USB3 prim pipe mux) reads 0 = PHY source as firmware leaves it, branch 0xf05c off; stock parks it on XO (2) until the PHY PLL locks and mainline gcc-sm8250 has no mux. Adding a phy-mux parked on XO did NOT fix the hang. dwc3-qcom as blacklisted module: QMP never probes (fw_devlink with dwc3), system still hangs ~30 s. Work saved on linux-74 branch wip-usb3-dec25. Tools: research/usb3-hang/peek (read-only /dev/mem; IO_STRICT_DEVMEM is off).
- Next idea: keep dwc3 USB2-only in DT and bring the USB3 PHY up by hand, or find what downstream does first (dwc3-msm only powers the SS PHY on cable attach; Samsung QMP init table).

## 2026-12-25 late: fingerprint through fprintd, lock screen unlock works

- Galaxy Companion's fingerprint page is a plain fprintd client (upstream agcarbajo main 13ed9f7; its "Test" needs fprintd's matched-name patch, not packaged on Arch). gts7xlwifi profile: "-fingerprint" -> "fingerprint" (on the tablet; upstream profile still has the minus).
- libfprint 1.94.100 + driver gts7xl (fingerprint/libfprint/0001-*.patch): virtual device (FP_GTS7XL_BRIDGE via /etc/systemd/system/fprintd.service.d/gts7xl.conf), mark it 'optional' in meson or it registers twice. Cross-built on the PC: arch/sysroot = tablet's /usr/include + /usr/lib/*.so* + pkgconfig, arch/aarch64-alarm.cross (--sysroot + -B$SR/usr/lib, qemu exe_wrapper, -Wno-redundant-decls), only target libfprint-2.so.2.0.0 (tests trip GCC 16 / glibc 2.43 headers). Installed over /usr/lib/libfprint-2.so.2.0.0 (stock kept as .stock).
- gts7xl-fpbridge (root, services gts7xl-fplegacy + gts7xl-fpbridge): HAL session, overlay events socket. Lock screen: GNOME's grab hides touches from the extension -> extension reports PASSIVE 1 and the bridge watches evdev, filtered by the sensor's raw touch position it learned from an unlocked touch (/var/lib/gts7xl-fp/sensor-touch, 2649 901). Sensor at panel (2661, 876) in transform 0 = 13.3 mm from the charging-port edge, centred (stock DT position).
- Gotchas: never kill the HAL (cancel + quit on SIGTERM); never power-cycle the sensor under a loaded TA (sensor power now held by fplegacy) - both leave every later session at error 1003 until reboot. fp-setup must not rbind /sys (umount -l of that copy unmounted the host's /sys/fs/cgroup: nothing could start; fixed with a tmpfs /sys + rslave binds). Don't build on the tablet (froze GNOME).
- pacman -Syu done 2026-12-25 with linux-gts7xl ignored (systemd 263, fprintd 1.94.5).
- Later the same night: enroll via fprintd/Companion works (overlay lift bug: Clutter sequences are new wrappers per event, never compare them; bridge now ends captures on evdev BTN_TOUCH 0; HAL auth cancelled after each result, else fprintd's duplicate-check identify blocks the enroll). Fixed sensor square instead of a finger-following spot (user request). fprintd 1.94.5 + VerifyFingerMatched patch (fingerprint/fprintd/) cross-built and installed: Companion's Test works (user confirmed). pacman IgnorePkg = linux-gts7xl libfprint fprintd.
- KDE Plasma (2026-12-25): native overlay fingerprint/kde/gts7xl-fpspot-wl (C, layer-shell + shm), autostart OnlyShowIn=KDE. Lock screen needs kde_lockscreen_overlay_v1: KWin grants it via X-KDE-Wayland-Interfaces in /usr/share/applications/gts7xl-fpspot.desktop (exe-matched, so no Python), and allow() must come after get_layer_surface (KWin findWindow). Placement: scale from the surface size, rotation from kscreen-doctor (Qt's dpr is wrong at KWin's 2.15). Enroll, unlock, lock screen confirmed by the user.
- Plasma "Disks & Devices" popup spam was gts7xl-gnss restarting every 5 s (super holds our own Android without gpsd; each attempt mounted vendor+system on loop devices). Now /var/lib/gts7xl-gnss.unavailable + ConditionPathExists.
- PAM: sudo and polkit-1 try pam_fprintd first (rootfs overlay); GDM dconf db enables fpspot. sudo itself won't prompt while /etc/sudoers.d/zz-claude (NOPASSWD) exists.
- Open: packaging (chroot under /home/jey/fp, kernel fp-series into main), upstream profile flip, KDE overlay.

## 2026-12-25 night: FINGERPRINT ENROLL RUNS ON MAINLINE (TA captures)

Samsung's stock HAL in the bionic chroot, TA securefp over the legacy QSEECOM path (src/linux-74 branch fp-test, patches in linux-patches/wip/fp-series):
- TZ takes the 18 MB securefp image and its 2 MB commands only from a pre-bridged fixed region (DT gts7xl,qsee-region at 0xe0000000, 40 MB, one SHM bridge at module init: `modprobe gts7xl-qsee region=1`). A per-allocation tzmem bridge gives SMC -22; plain CMA too (bridge required). Each app's image stays in place (bump allocator), command buffers above 32 MB, response right after the request.
- fingerprint/fplegacy.c: socket daemon on /dev/gts7xl-qsee (same wire protocol as fpqsee), one thread per connection (the HAL keeps securefp and authhat open). Op 5 sends the response area too: THE fix for status 51 / TA death on op 0x5f — the HAL stages input in the response half of stock's shared buffer.
- LD_PRELOAD libgts7xlprop.so (prop-shim.c): ro.hardware.keystore=mdfpp -> skeymast path for the HAT key (keymaster64 path fails). Gatekeeper: fp-hal `gkenroll <pin>` / `gkverify <pin>` through gatekeeper.mdfpp.so give the 69-byte HAT for `enroll <gid> <timeout>`.
- Samsung request() at fingerprint_device offset 208: 22 = optHbmInterrupt (2 = sensor area lit at HBM -> capture, 1 = finger up), 35 = update_TSP_Status. Stock flow: touch IC scrub 15 (down) -> SystemUI HBM circle -> request(22, 2); scrub 16 (up) -> request(22, 1).
- Tested: preenroll challenge, gk enroll/verify, enroll -> after `req 22 2` acquired 10001..10006 and msg 3 (enrolling, 100 left), same as the stock 4.19 kernel. Lookup (APP_LOOKUP) still fails for our loads (keymaster64 from UEFI is found).
- Bring-up: fingerprint/tools/fpup.sh (mounts, modules, fplegacy), fpsys.sh (small /sys with lcd/panel from lcd_id), fpon.py (sensor power + SE7 clock). samsung-gw9558-tz probe at boot races the QUP clocks (core_2x stuck): reloaded in fpup.sh.
- REAL FINGER ENROLLED by the user (17 steps, postenroll 0, template in /var/lib/gts7xl-fp/biometrics/fp) and RECOGNIZED (auth: msg 5 with fid 1; other finger -> fid 0) with fingerprint/tools/fp-enroll-gui.py (FP_MODE=enroll|auth): GTK4 fullscreen, a touch away from the spot moves it (~/.config/gts7xl-fp-spot), touch on it -> backlight 2047 + req 22 2 after 90 ms, lift -> req 22 1. The gatekeeper handle does not survive a reboot: gkenroll + gkverify every enroll.
- Next: fprintd bridge (PAM: GDM login, sudo, unlock), packaging (systemd units for fplegacy + chroot, region DT + gts7xl-qsee into the main series), APP_LOOKUP fix, gw9558 boot probe race.

## 2026-12-25 evening: fingerprint, securefp DOES load on this TZ

- Recovery is now the Samsung 4.19 TWRP (out/twrp-btrfs2.img; mainline TWRP saved as backup/recovery-mainline-20261225.img). From Linux: static repo/tools/rr.c (reboot("recovery")) gets there; `systemctl reboot recovery` over ssh did nothing.
- In it, Qualcomm's own qseecom + fingerprint/tools/qsee-probe (signed with src/twrp-kernel/out/certs): `securefp` start 0, `authhat` 0. After securefp: `fingerpr` and `esecomm` fail (scm -22). So TZ accepts securefp; on mainline it was the reverse (fingerpr loaded, securefp -47): fingerpr and securefp look mutually exclusive, and our test loaded cmnlib + cmnlib64 by hand first.
- Stock qseecom DT: qcom,no-clock-support (no CE clock votes), qcom,commonlib64-loaded-by-uefi (cmnlib64 never loaded by HLOS for 64-bit apps; securefp and fingerpr are ELF64), qcom,appsbl-qseecom-support (region already notified), image via dma_alloc_coherent from qseecom_region (CMA 28 MB, shared-dma-pool), SHM bridges registered over the TA and qseecom heaps at init. SCM app start = TZ_OS_APP_START_ID with (mdt_len, img_len, phys), same as ours.
- Next: mainline with the wip loader, in stock's order: no cmnlib/cmnlib64, securefp first, never fingerpr; image in a bridged buffer.

## 2026-12-25 later: SPSS ruled out for sleep, Bluetooth blocked suspend

- SPSS on kona is started by UEFI (stock spss_utils: "SPSS is loaded now by UEFI"), so PAS 14 load from Linux is refused (supported 0, init_image -22, also with CX/MX TURBO votes). TZ accepts `qcom_pas_shutdown(14)` (tools/spss-boot, `shutdown=1`). 300 s suspend with SPSS shut down: ~210 mA, aosd/cxsd/ddr 0. Not the blocker. (Stock talks to it over a glink "spss" transport, sp_scsr mailbox; mainline has none.)
- Already ruled out by earlier sessions, for the record: GPU (gpu+gmu disabled DTB), DSPs, PCIe, LPASS, display RSC (mode 2 works), IPA/CVP/Venus running, SPSS load_state off. Left: NPU booted, TZ/hyp-side votes; DDR stays at 300 MHz in sleep = some non-APSS DRV votes DDR bandwidth.
- Bluetooth: gts7xl-bluetooth hook's `rfkill block` sometimes hits a wedged QCA6390 (Frame reassembly failed, 0x2039 tx timeout, hardware error 0x8e); QCA_BT_OFF stays clear and qca_suspend returns -110: every suspend aborts. 0108 skips in-band sleep for a closed controller; suspend then goes through. Root cause of the wedge open.
- Bootloader mol holds (sm8550-mainline PR #11: QMP `{class: cx_mol, res: cx, val: off}` + `{class: ddr_mol, res: ddr, val: off}`, both answered 0): 180 s suspend still aosd/cxsd/ddr 0, ~250 mA. Not it. Drain rose over this session's experiments (SPSS shut down, BT reloads): compare only fresh boots.
- Fingerprint test plan (open): load securefp through Qualcomm's own qseecom in the 4.19 TWRP kernel (CONFIG_QSEECOM=y, module signing key in src/twrp-kernel/out) with fingerprint/tools/qsee-probe (built, signed). If it loads there, the -47 is our legacy loader; if not, a TZ-side condition. The 4.19 image does NOT boot from `boot` (header v2 as is, or v1 + appended DTB, with or without stock dtbo): ABL falls into download mode. It only boots from `recovery`, which needs the user's OK. odin4 flashes but this download mode does not take it; tools/dl-reboot.py (pyusb Odin handshake + reboot) leaves download mode, but a boot that fails lands there again. Restored: boot = out/lpm9.img, dtbo = blank (backup/dtbo-blank-20261225.img).
- SLPI SMP2P sleepstate (stock qcom,smp2p-sleepstate: bit 12 of "sleepstate" on the SLPI edge, cleared at suspend; ported, driver + DT committed in src/linux-74): fresh boot, 300 s: 17 mAh (~200 mA), aosd/cxsd/ddr 0. Kept (stock has it), not the blocker.
- DANGER, learned the hard way: the RPMh SLEEP set is applied whenever the CPU cluster idles deeply, not only in system suspend. Mirroring every LDO vote into the sleep set at LPM (experiment, out/sleep2-ldolpm.img) dropped UFS's rails during normal idle: ext4 I/O errors 20 s after boot, UFS wedged (DID_ERROR) for the session. Rescue/stage 1 runs the SAME kernel, so it could not write either (and a half-run flash left boot zeroed). Way out: initramfs `/bin/reboot-recovery` (reboot("recovery"), PMIC register only) -> TWRP in recovery (own kernel) -> adb flash boot + `e2fsck -fy` sda36 (clean). Any sleep-set regulator change must be limited to system suspend and must leave UFS (L17A vcc, L6A vccq, S4A vccq2) and other active rails alone.
- Host USB net for stage 1/Rescue: NM profile gts7xl-usb1 (172.16.42.14 on enp0s20f0u1i2); serial via repo/tools/ts.py.
- sleeptest.sh (scratch): `setsid sh /tmp/sleeptest.sh <s>` logs counters + charge_now to /var/tmp/sleeptest.log (its mA line is wrong: use mAh*3600/s).

## 2026-12-25: charger mode (LPM), shutdown panic, charging status

- Charger mode works (photo: 9 %, 2.50 A, 3.90 V, 24 C). ABL's LPMModeChecker (abl.img, LZMA at 0x3078, LinuxLoader) enters it only when the cable is present AND the PMIC PON reason has no HARD_RESET bit; then bootargs get `androidboot.mode=charger androidboot.baseband=lpm`. init runs `/s1/s1ui --charger` and loads qcom-vadc-common, qcom-spmi-adc5, thermal-generic-adc (the fuel gauge MFD waits on the PMIC ADC: without them -1 %, 0 V, -100 C) and pca9468.
- Every power off and reboot oopsed in PID 1 (pca9468_i2c_shutdown read a psy from i2c clientdata that probe never set) -> panic -> panic=30 restart. That was "power off reboots" (PON HARD_RESET, so no charger mode), the 30 s slow reboot/shutdown, and the old "poweroff on charger boots Linux in 40 s". Fix 0107. The module lives on the rootfs too: the oops stays until the new .ko is installed there.
- Ruled out on the way: PS_HOLD reset type / PSCI SYSTEM_OFF. qcom-pon shutdown type + msm-poweroff ahead of PSCI kept on src/linux-74 branch `pon-pshold-attempt`, not needed.
- GNOME "not charging": max17042 status from the instantaneous current; a PC port gives ~1.05 A (AICL walks 2 A down), load peaks go above it. 0106: status from AvgCurrent.
- PPS direct charging did not start at 1 % (vbat 3.57 V, "charge pump not active"), 9 V PD instead. Retest higher.
- Charging screen look: the bootloader shows its own icon first (160 px JPEG carved from abl.bin, grey #262626 ring + bolt, drawn at 2800/1280 scale = r 144..176 at the screen centre; fb is landscape 2800x1752). Stock One UI's lpm ring (/system/media/charging_vi_level1-4.spi, same r 144..176): gradient arc + round head fading into #6c6c6c, turning; level 1-4 = green/teal/cyan/purple = normal/fast/super fast/2.0. s1ui copies that. User: "great now".
- .spi = Samsung MAET codec (libmaet.so: maetd_create/decode/config/clone, as /system/bin/lpm uses it). Reference decoder runs on the host: bionic harness + qemu-aarch64 with research/android-system + the runtime APEX (thread count 1 in the create descriptor, else it calls lpm's thread-pool callbacks). Open decoder/encoder = later side project (public repo OK'd by the user).
- Local build like CI: scratch build-local.sh (src/linux-74 detached at 0105 + 0106/0107, LOCALVERSION -18 so the CI modules still load). WIP from 2026-12-06 (IPA, rpmh debug) saved on branch `wip-ipa-rpmh-dec06`.

## 2026-12-05 night: Linux 7.4-rc5 through `pacman -Syu`

- Kernel branch `gts7xl-7.4` (src/linux, worktree src/linux-74): v7.4-rc5 + our series, 99 of 101 applied (0075 UFS lane clocks and 0083 drm fence BUG dropped: upstream fixed both), max77705 PASS2 conflict resolved to upstream, misc/Makefile context, plus one fix: s5k-tab pad ops take `struct v4l2_subdev_client_info` (v7.4 API). Built with the tablet's config + olddefconfig, LOCALVERSION -1 -> 7.4.0-rc5-gts7xl-1; initramfs = the flashed one with mods/ swapped for 7.4 Wi-Fi modules (scratch swapmods.sh, same selection as stage1/assemble.sh).
- module-repo.py: version_of handles rc (7.4.0-rc5-gts7xl-1 -> 7.4.0rc5.1-1; vercmp: 7.3.0-0 < 7.4.0rc5.1-1 < 7.4.0rc6.x < 7.4.0.x).
- Flow: the running 7.3 kernel packaged as linux-gts7xl 7.3.0-0 (dc3.img) and installed once with `pacman -S --overwrite` (hook: "already holds this kernel"); 7.4 package published to [gts7xl]; on the tablet `pacman -Syu` -> one package, hook wrote boot (read-back OK, previous in /boot/gts7xl/boot-prev.img = dc3), kept 7.3 modules; reboot -> 7.4.0-rc5-gts7xl-1.
- On 7.4: no failed units, no new kernel errors; DSI + DP, GPU, touch, pen, pogo keyboard/touchpad, Wi-Fi, BT + S Pen (docked, charging), speakers + stereo mic, sensord (accel/light/mag/gyro), 3 cameras capture, fuel gauge, Galaxy Companion. Not tested yet: direct charging (unplugged), suspend, HDMI picture.
- /usr/lib/modules/7.3.0-gts7xl.nov8 moved to /boot/gts7xl/modules-7.3.0-gts7xl.nov8 (the hook removes unowned module trees).
- Open: module-repo.py + linux-gts7xl.install + build.yml (CI) are still uncommitted; the CI path is not run. Decide whether the project base moves to 7.4 (then regenerate linux-patches from gts7xl-7.4).

## 2026-12-05 night: Galaxy Companion in the [gts7xl] repo

- galaxy-companion 1.0.1-2 (built from JeyKul/galaxy-companion `integration` with packaging/arch/PKGBUILD) added to the `modules` release by hand: repo-add on the downloaded gts7xl.db, package + db uploaded with --clobber. Tablet: `pacman -Si gts7xl/galaxy-companion` works; arch-setup installs it.
- CI regenerates gts7xl.db from scratch (tools/module-repo.py) and will drop it on the next run. The uncommitted module-repo.py/build.yml rework (kernel as linux-gts7xl package, per-run LOCALVERSION) is not mine to finish here: when it lands, have it repo-add the latest galaxy-companion package from github.com/JeyKul/galaxy-companion/releases.
- Device image: Samsung's public store resources.samsungosp.com/v1/products/<code>.json (no account/token) replaces the SCPM flow in PR #3.

## 2026-12-05 evening: automatic direct charging run, CV phase, Galaxy Companion

- First automatic run (UGREEN 100 W, APDO 6 3.3-11 V 3 A): started at 84 % on its own, PPS at the 10.48 V ceiling, charger in current limit at the 2.55 A target, ~4.0 A into the battery at 4.28 V (~17 W, was ~9 W), die 46 C, batt 29.5 C. PCA9468 IIN ADC under-reads (0.8 A shown, ~2 A real): the fuel-gauge cross-check regulates. Handed over at 4.30 V after 75 s (85 %): IR drop under 4 A.
- 0101: CV phase (target -100 mA/s while VBAT > 4.30 V, top-off 500 mA, hard stop 4.33 V). Run: CV from 4.30 V at 86 %, 85 -> 87 % in ~90 s at ~3 A, then "charge pump not active" without fault bits at target 2.15 A (MAX77705 took over, safe). Suspect: PPS kept at 10.48 V while its current limit drops (stock lowers the voltage in CV). 0102 logs STS_A-D and ta/vin/vbat at that stop: read it on the next run.
- 0100: GARAGE_STATUS (0xee) every 30 s, reply packet (0x0e, 0x06) -> pen_charging / pen_orientation (S9U names). Flashed out/dc3.img; pen_charging works from the dock state; no garage reply seen yet (orientation unknown, pen was undocked; check with dump=1 while docked).
- Galaxy Companion replaces gts7xl-spen and Pen Actions: profile gts7xlwifi with spen-dock + spen-remote (pen_docked, pen_ble_reset), its pairing service paired/connected the pen (battery 100, button actions, gestures). KDE front end (Kirigami, galaxy-companion-kde) and an Arch PKGBUILD in our fork (branches kde, gts7xl = upstream + PRs #2 #3 + kde); package installed on the tablet. Upstream CI (podman) passes on main, PR #2 and #3.

## 2026-12-05: built-in S Pen pairs (BLE)

- The 0xe8/0xe9 charge toggle never made the built-in pen advertise. Digitizer RESET (0xea, `ble_charge` 2) does: "SPEN NA", service 0xfd6c, Wacom address. Calling Pair() from the tablet times out and loops.
- Fix from the Tab S9 Ultra mainline port (agcarbajo/ubuntu-galaxy-tab-s9-ultra, scripts/probe-spen-pairing.py, samsung_wacom_w90xx.c): only Connect(); the pen starts pairing itself, a DisplayYesNo agent accepts. Paired as "SPEN 02 (A1DC)", button and air gestures work, battery 40.
- gts7xl-spen: RESET + KEEP_ON (0xec) only while no pen is bonded (RESET destroys a bond), adapter Pairable, agent accepts S Pens only. Clean test: no bond -> connected in 12 s.
- 0099 (flashed, out/dc2.img + out/dc2.dtb): pdct IRQ -> SW_PEN_INSERTED + pen_docked, charge work ENABLE+START, KEEP_ON after 1 s, KEEP_OFF on undock, pen_ble_reset (RESET only while docked); gts7xl-spen resets through it. Pen battery 40 -> 70 % on the rear. Was planned as: pdct = TLMM 7 (stock `wacom,pdct-gpio`, high when docked, verified), ENABLE+START, KEEP_ON after 1 s, GARAGE_STATUS (0xee) every 30 s, KEEP_OFF on undock; reset only when docked.

## 2026-12-05: magnetometer calibration

- No Samsung mag data in efs/sec_efs (FactoryApp/sensors empty). Persist registry: ak0991x fac_cal corr_mat (soft iron, applied in the DSP), fac_cal bias 0, sns_mag_cal_persist_s0c0 (gauss) from stock: accuracy 0.
- Raw field ~375 uT (hard iron). `mag_cal` (on-change, sns_cal_event msg 1022: packed bias field 1, status field 4) converged after ~16 s of figure-8s without the cover: bias (-123.5, 22.9, 329.4) uT, status 2, and the DSP wrote it back to the registry (accuracy 2).
- sensord: decodes msg 1022 (`--stream mag_cal` prints `cal ...`), new `--cal TYPE` enables the cal sensor on the same client (on-change enable, continuous answers error event 130) and subtracts its bias once status >= 1; accuracy = cal status. gts7xl-sensord-motion mag uses `--cal mag_cal`. ssc-magn now ~0.53 G.

## 2026-12-05: main mic (DMIC1) works

- VA DMIC MUX0 = DMIC0/1/2/3 all carry signal (mono, hw:0,1, Pulse source suspended). 700 Hz tone from the speakers (Goertzel): silence ~0-2, tone ~1000 on DMIC0, 1, 2 and 3. DMIC0 = DMIC1 and DMIC2 = DMIC3 nearly sample-identical: two mics on the two data lines (gpio7, gpio9). DMIC4/5 read 0 (gpio12/13 not muxed; stock gives DMIC5 MIC BIAS External2).
- 0098 drops the 1-channel VA fixup; audio-up routes DEC0 = DMIC1 (main, left), DEC1 = DMIC3 (sub, right), Pulse `mic` 2ch. Through Pulse with the tone: 3088 / 2962, silence 0 / 0. Module swapped live (no reboot).
- "Main mic reads zero" is outdated (likely fixed by input-enable on dmic01 data). Stereo needs the VA_CODEC_DMA_TX_0 1-channel fixup in sm8250.c lifted. Test script: scratch mictest.sh.

## 2026-12-05: direct charging in the kernel (0096, 0097)

- 0096: max77705_usbc exports a PPS API (get/pps_apdo/pps_set/pps_stop/pps_active); debugfs `pps` uses it. 0097: `pca9468_charger` (module), DT node charger@57 with `samsung,usbc` and `samsung,fuel-gauge`. Loop = gts7xl-dc in the kernel: starts by itself on a PPS source when VBAT 3.5-4.20 V and batt 15-38 C, stops at 4.30 V (restart below 4.10 V), throttles at batt 38 C / die 85 C, stops at 42 C / 110 C, 3 faults per attach max, wakelock while running. IIN = max(ADC, fuel-gauge power / 95 %).
- sysfs: /sys/class/power_supply/pca9468-charger/{enable,state}.
- Built in a clean worktree src/linux-dc (HEAD + the two patches) with the tablet's /proc/config.gz and the initramfs extracted from the flashed boot (out/initramfs-20261205.cpio); DTB = running DTB (has a linux,cma node not in HEAD) + charger node (out/dc.dtb). Flashed out/dc.img; previous boot in backup/boot-history/boot-20261205-running.img. Boots, driver idle at 95 %. Loop not yet run (needs < ~80 %).
- 100 W charger: all PDOs at 3 A (60 W); 5 A needs an e-marked cable, tablet max 45 W anyway.

## 2026-12-02: direct charging (PCA9468 + PPS)

- Stock DT: `pca9468@57` on i2c-0 (same bus as the MAX77705), iin 2.55 A, ta-max-vol 10.5 V, ichg 6 A, 2:1 mode, fsw 3; `sec-direct-charger` with max77705 as main charger. Device ID 0x18 answers. Enable is the STANDBY_EN bit (the gpio173 in DT is parsed but unused by Samsung's driver).
- PPS in max77705_usbc (patch 0094): debugfs `pdos` and `pps`. Stock order: SET_PPS (0x3c) on at 5 V first, then APDO request (0x3a: pos, mV/20, mA/50); result 1 without it means "invalid APDO position". The 100 W charger offers APDO 6: 3.3-21 V 3 A.
- `rootfs/overlay/usr/local/sbin/gts7xl-dc` (userspace prototype, by hand): Samsung's preset (max(8.0 V, 2*VBAT+0.6 V), PPS current = input target) then raises the PPS voltage until the PCA9468 input current reaches the target; temperature throttles the target (batt 38 C, die 85 C), hard stop only on faults or 50/110 C; stops at VBAT 4.30 V for the MAX77705 to finish. Register access needs SMBus transfers (repeated start).
- Results: target 1.5 A held at 1.09 A input (charger current limit below the request); target 2.5 A: 2.06 A in, 4.1 A into the battery at 4.2 V (~17 W, was ~9 W on 9 V), die 45 C, limited by the then 9.78 V ceiling (about 1.2 V drop to the chip). Ceiling now 10.5 V like stock: not yet run, the charger dropped its APDO at the next renegotiation (multi-port charger?).
- Next: kernel PCA9468 driver + the loop in the kernel or charge-control, CV handover, automatic start on PPS chargers. gts7xl-gnss crash-loops every 5 s on the AOSP vendor (loop mounts in dmesg).

- 10.5 V ceiling, target 3 A, 61 % (VBAT 4.14-4.29 V): ~4.9 A into the battery (~21 W), die 48 C, batt 28.7 C, charger in current limit at its 3 A. The PCA9468 IIN ADC under-reads at this level (1.25 A shown, ~2.5 A real from battery power); in the 2.5 A run it matched. The controller must cross-check with the fuel gauge before this runs unattended.
- 45 W (stock max_charging_charge_power 0xafc8, dc_step_chg_val_iout 8 A at the battery) needs a PPS source of ~4.5 A: a 5 A e-marked cable and a charger whose APDO goes that high. This charger/cable offer 3 A on every PDO, so ~25 W is the ceiling here; MAX77705_PPS_MAX_MA (3 A) would need raising for more.
- Device image for the companion app (user's idea, agreed with its owner): Samsung Settings' DeviceImageManager (com.samsung.android.settings.deviceinfo.aboutphone.deviceimage) receives it from another app; SCPMAgent (com.samsung.android.scpm, user's pointer) is the source: SecSettings registers with it (app id s5d189ajvs, broadcast com.samsung.android.scpm.product.UPDATE.s5d189ajvs, ProductDataSet: modelName, image_url per resolution, saved as DeviceImage.png). SCPM's ProductApi calls the ODM/DOS endpoint /pki/v2/products/fetch-by-model-names-and-colors on a host from https://ers.samsungcloud.com/ers/v1/endpoints, which answers 400 'Invalid format - x-sc-app-id' without Samsung's client headers. Next: decompile SCPMAgent (jadx) for the headers and body.
## 2026-12-02 early: fingerprint, legacy load vs QTEE (continued)

- Stock libQSEEComAPI recorded in the chroot (`fingerprint/qsee-record.c`: fake /dev/qseecom + fake ION): version query (ioctl 10), loaded query (15), image from ION heap 19 (qseecom_ta_mem), LOAD_APP (7) with mdt_len 7464 / img_len 17994526 = .mdt + .b00-.b07 back to back (same as ours), sb 4198400 from heap 27 + SET_MEM_PARAM (8). No fallback when the load fails.
- qseecomd listener table: fs 0xa, time 0xb, gpcancel 0x1100, rpmb 0x2000, ssd 0x3000, secureui 0x4000, gpfs 0x7000, qisl 0x9000, spl 0xb000, ops 0xc000. Register = QSEE_OS svc 2 cmd 6 (fallback 1), args (id, BUF_RW sb, len); all ten register.
- Legacy APP_START: needs cmnlib64 first for 64-bit apps. With listeners registered, fingerpr (8.4 MB) reaches INCOMPLETE asking listener 0x2000 (RPMB). securefp (18 MB, VA span 0x112b000) always fails: SMC a0=-2, a1=-47; also with sensor power + SE7 clock, without QCOMTEE, with 13 MB of other apps loaded (space is not it). App region notify answers -8 (bootloader already did it).
- QTEE route: securefp loads; inline buffer cap is about 4 KB per direction (-95 above). Trimmed control commands pass, Prepare (cmd 1) answers 51 (size check), then the TA is defunct (-90). So it needs the full 2 MB buffers.
- securefp metadata `p=8:cc7528cf3f4089,82:6`, fingerpr `p=8:cc7528cf3e4089,82:6`: one extra privilege bit, likely what -47 is about. Strings: Goodix optics engine, OTP/calibration in RPMB, `sec_tzspi_open`.
Open: what TZ state makes the extra privilege grantable on Android (SPSS? another TA such as skeymast/tz_iccc loaded first?), or QTEE memory objects as the 2 MB request/response.

- (later) -47 on legacy APP_START is not about: listeners (all 10 registered), sensor power/SE7 clock, QUP wrapper 0 core clocks + qup ICC + CX (now held by samsung-gw9558-tz, wrapper 0 is disabled in the base dtsi so mainline never votes them), GPI mask (same 0x7ff as stock), load order (skeymast/authhat first), app region (notify answers -8: already set), physical address (0xe03.. and 0xb53..). esecomm (eSE, also secure SPI) fails the same way; sec_fr also gets -47 once cmnlib/cmnlib64 were loaded twice in one boot, so -47 is a generic load-stage failure. QSEE log buffer (APP_MGR cmd 6) registers but stays empty.
- Next idea: capture a stock boot (One UI / NERV on the downstream kernel) with /proc/tzdbg/qsee_log and qseecom debug to see securefp's load and any SMC we do not issue.

## 2026-12-01 night: fingerprint with Samsung's stock stack (in progress)

Goal: the stock T970 HAL (`fingerprint.default.so` -> `libbauthserver` -> `libbauthtzcommon`) unchanged, on Linux.
Done and working:
- Kernel `samsung-gw9558-tz` (drivers/misc): `/dev/goodix_fp` with Samsung's ioctls (power gpio117, reset gpio127, SE7 clock), `/sys/class/fingerprint/fingerprint/*`. DT node in the board dts. Tested power/reset/clock.
- QCOMTEE on SM8250 works: AppLoader UID 122 (QSEEComCompat) loads `securefp` (18 MB) and `sec_fr` from apnhlos with loadFromRegion (memory object must stay alive). Needs S9U's `qcomtee-use-tzmem-pool` + `qcomtee-bridge-large-objects` and CMA 256 MB (DT `linux,cma`, was 32 MB).
- Bionic chroot (`~/fp/root` on the tablet): linker/bionic from the NERV GSI runtime APEX, VNDK 30 from system_ext, stock vendor/lib64 from backup/super/vfs, `libc++` from system (drop VNDK's). apnhlos at `/vendor/firmware_mnt`, sec_efs (calibration `biometrics/meta`) ro at `/efs`.
- `repo/fingerprint`: `qseecom-shim.c` (bionic libQSEEComAPI.so, the 5 calls libbauthtzcommon imports), `fpqsee.c` (daemon, libqcomtee), `fp-hal.c` (drives the HAL from stdin). The stock HAL opens, loads securefp and sends commands 0x10, 0x0c, 0x01...
Blocker:
- The TA's commands are 2 MB request + 2 MB response (sb 4194624). QTEE answers -95 MAXDATA for inline buffers above a few KB, so the compat object path cannot carry them.
- Legacy SCM path (what Android used, physical addresses, no size limit): added `qcom_scm_qseecom_app_load()`/`_shutdown()` (QSEE_OS/APP_MGR cmd 1/2/7) and `/dev/gts7xl-qsee` (lookup, load, send, shutdown). cmnlib + cmnlib64 then sec_fr (5 MB), skeymast, authhat load and get app ids; 64-bit apps need cmnlib64 first. fingerpr (8.4 MB) and securefp (18 MB) fail with SMC -EINVAL at the same address where 5 MB loads work. QTEE-loaded apps are invisible to legacy lookup.
Next: why TZ refuses >5 MB legacy images (Android loads them from the qseecom_ta_mem ION heap, one SHM bridge over the whole region; try that exact setup), or QTEE memory objects for the 2 MB buffers.
Test build lives in src/linux-clean (not committed): qcomtee patches, MAX_INBOUND 16M, TZMEM min 64K, qcom_scm app load, gts7xl-qsee, gw9558 driver, CMA, debug WARN in i2c-qcom-geni.

## 2026-12-01: fresh Arch install, kernel to 0093, GNOME fixes

- Tablet had the CI kernel of 2026-11-08 (no CI kernel since). Built HEAD (0001-0093) locally like build.yml (`LOCALVERSION=` or the release gets a `+`), flashed with boot backup `/boot/gts7xl/boot-nov8.img`, old modules in `/usr/lib/modules/7.3.0-gts7xl.nov8`.
- Copying new modules over the old tree left 35 stale `.ko` for code now built in (`mdt_loader.ko`): modprobe Exec format error, no ADSP/SLPI/CDSP. Replace the tree, never merge.
- `vendor` is now the AOSP 17 build: firstboot only knew stock `firmware/cs35l40-*`, amps ran without protection firmware. Firstboot falls back to `firmware/cirrus/cs35l41-*` (fixed). GNSS still needs stock `bin/hw/gpsd`, missing on AOSP vendor: ship it via the AOSP proprietary dir or take it from `backup/` super.img.
- GNOME 51.1 brightness: `brightnessManager.js` keys monitors by EDID vendor/product/serial; the DSI panel has none, null breaks the GVariant, brightness never saved. Overlay with `?? ''` through `G_RESOURCE_OVERLAYS` (user drop-in, 51.1 only). Send upstream.
- GNOME auto-brightness drives the panel to 2047/2047 at 4-6 lux: turned off; light sensor scale/calibration to check.
- UPower reports a keyboard backlight with max 0 (none exists): gsd-power asserts.
- Suspend: old kernel showed `geni_i2c ... -13` floods on i2c-5 (touch) and i2c-9 (pogo) and pogo `header read failed: -6` after cover close; new kernel clean on rtcwake, cover close still to test. Debug WARN_ONCE in geni_i2c_xfer in the test build (src/linux-clean, not committed).

List: GNOME cover sleep, keyboard/touchpad after sleep, brightness, mics, magnetometer, DP over USB-C, fast charging (25 W PPS), Galaxy Companion profile + KDE frontend, fingerprint (stock TA and libs), GNSS on AOSP vendor.

## 2026-11-04
- SLPI sensor bisect (configs and registry entries removed, 60-70 s per run): crash at t+10 s with every set except bridge_driver_0 + pah_8011 + veml3328 all removed (no crash, twice). Any two of those still crash. With all three gone: no crash but `--list` shows 0 sensors. Backup of the original registry and configs on the tablet: /var/lib/gts7xl-sensord-backup; restored afterwards.
- SLPI crash: not unused regulators (regulator_ignore_unused, crash unchanged). Coredump text: `sns_thread_manager.c:437: SEE Sensor exceeded processing time limit`, the thread watchdog; no sensor named in readable strings. Non-verbose --serve: crash unchanged. --list at t+4 s: SSC up (node 9 port 13), only `registry` listed, crash before t+8 s. Dump: research/sensord/slpi.core (local, 21 MB).
- sensord step 5: stock soc0 values read in TWRP (platform_subtype `strange`, subtype_id 2; served guesses were wrong, fixed in the serve dir). With writes allowed, temp.json renames succeed (49) and sns_reg_version is written, no sns_registry call seen. Same crash ~41 s in: EF:sensor_process UTMR_CLNT_1 0x107c sns_thread_ma; remoteproc recovered the SLPI.
- Panel mode 1 default, msm loads first: boot clean in log. sensord steps 1-4: tests pass, SLPI boots with the `&slpi` node (local commit, becomes 0043), trace: 59 vendor configs, 193 registry entries, soc0 and ssc_hw_rev read; denied writes to temp.json and sns_reg_version retried; sensor_process crashed about 41 s after start (EF:sensor_process UTMR_CLNT_1 sns_thread_ma). Trace in research/sensord (local).
- Panel handoff test, 5 boots (modes 1,1,2,2,0): all reach desktop, no DSI errors. Only boot 2 (mode 1) clean by eye; the others showed one glitch line at the start. Log: research/display/handoff-test.txt (local).
- Reviewed branches. `panel-handoff`: patches apply and build, installed for testing (backups in /var/lib/*.before-handoff), boot test pending. `sensord`: reads stock partitions read-only, implements the `sns_registry` interface hexagonrpcd lacked; untested. Both add a patch 0040: renumber on merge.
- CLAUDE.md added. Optional modules come from the `gts7xl` pacman repo (`modules-repo/`).

## 2026-11-04: SLPI crash fixed by sensor rail L8C
- Stock SSC has `sensor_vdd-supply = <&pm8150a_l8>` (1.8 V). Mainline had no ldo8 on pmic c.
- Added `vreg_l8c_1p8` always-on. Full registry + config set: no watchdog crash, SLPI stays running.
- `--list`: accel/gyro lsm6dso, mag ak0991x, gravity, rotv, game_rv, gyro_cal, mag_cal, amd, tilt. Light (veml3328) still missing.

## 2026-11-04: regulator_ignore_unused dropped
- Removed from CONFIG_CMDLINE. Wi-Fi, display, audio, 15 video nodes and 11 SLPI sensors still OK.

## 2026-11-04: rails L4C/L10A/L16A test
- Samsung overlay sets all three always-on. Added them; user saw something break, went to TWRP. Kernel log clean (irq 156 "nobody cared" is old). Reverted; DT kept at research/sensord/dts-rails-l4c-l10a-l16a.dts.
- gpio67 (stock proxy_int, no pull): no effect on veml3328. Reverted.
- Cause of the blank panel: the forced voltages. Readback (rpmh_read) of the bootloader's votes: L10A 2.96 V, L16A 2.704 V, L4C 1.808 V. Forcing 2.9 V/2.8 V blanks the panel. Without min/max the rails read "unknown" and regulator-output can't probe.
- Fix (0045): all three always-on at the bootloader voltages, HPM. Panel OK, no deferred probes, L8C on, SLPI stable, 12 sensors including ambient_light (veml3328_0). Still missing: the second veml3328 (bus 5), rgb, bridge_driver_0 (bus 7, 0x2a), device_orient.

## 2026-11-04: shutdown hang, auto-rotate, rail readback
- iio-sensor-proxy hung 90 s on stop: its own libssc driver (udev sets IIO_SENSOR_PROXY_TYPE=ssc-* on fastrpc-sdsp) waits for hexagonrpcd. 81-gts7xl-sensord-no-libssc.rules clears it; stop takes 28 ms.
- 71-gts7xl-sensord-start.rules was never installed on the tablet, so sensord never autostarted. Installed; fs + accel services start at boot.
- Auto-rotate: sensord --uinput -> iio-sensor-proxy input-accel; monitor-sensor reports all 4 orientations.
- kwin "Atomic commit failed: EBUSY" 2-22 per boot, only during startup/use, 0 when idle. Not the rails. Open.
- Readback of undefined rails (name-only nodes for L1/3/7/11/15/18A, L1/2/3/6/9/10/11C, +/- BOB): both boots had a dark panel, and SSH didn't answer on the second. Defining these nodes is not side-effect free. Dropped. DT kept at research/sensord/dts-readback-allrails.dts.

## 2026-11-04: trackpad test C (live SLPI vs stopped)
- 60 s each, finger moving, /dev/input/event5 SYN_REPORT gaps >150 ms (research/../gaps.py logic).
- Run 1: serving 2854 frames, 12 gaps, 8 s stalled (max 2.7 s) | stopped 721 frames, 43 gaps, 47 s stalled (max 5.4 s).
- Run 2 (reversed): stopped 1076 frames, 49 gaps, 42 s (max 5.7 s) | serving 2242 frames, 23 gaps, 31 s, but one gap was 22 s (~9 s without it).
- Supports cause 1 (MCU blocks on a silent SLPI) in both orders. Trackpad still stalls with the SLPI serving: bridge_driver_0 (bus 7, 0x2a, the likely lid-angle link) never probes. Next: get bridge_driver_0 up.

## 2026-11-04: light, rotation, tablet mode, trackpad axes
- Trackpad: raw x/y are already right (0046). The old rotation was wrong.
- Light: veml3328 reacts (8 to 3200 lux). kwin 6.8 uses iio-sensor-proxy ClaimLight. New ssc-light-bridge IIO device (0047) plus gts7xl-sensord-light service (stream -> in_illuminance_input every 0.5 s). monitor-sensor --light shows real values. Restart=always: at boot the SSC registers light late.
- Rotation: landscape with the camera on top reads +g on sensor X. ACCEL_MOUNT_MATRIX "0, 1, 0; -1, 0, 0; 0, 0, 1" gives normal.
- Tablet mode: SW_TABLET_MODE switch on the pogo driver (0048), = !conn, 2 s debounce. Detach -> 1, attach -> 0, tested.

## 2026-11-04: brightness floor, installer, docs
- 0% brightness nearly blanked the panel: 0049 maps 0..2047 onto min_brightness (64)..2047. User: 0% now fine.
- KWin learned autoBrightnessCurve [[0,1]] (0 lux -> 100%) and stuck at 100%. Fixed by editing it with sddm stopped (KWin rewrites on exit).
- Installer now builds and installs sensord (gcc only during the build), adds iio-sensor-proxy, enables gts7xl-sensord-setup (extract once + start the SLPI). Extractor defaults set to the tested strange/2/65536/r06.
- Docs: docs/sensors.md, docs/keyboard-cover.md, display.md brightness; README status rows updated.

## 2026-11-04: S Pen Pro reconnect loop
- Not Bluetooth instability. The pen's bond went stale: the pen answers its button characteristic (9ee7ba08-...) with ATT Insufficient Authorization, and the daemon retried Connect every 5 s ("Operation Not Authorized").
- SMP re-pairing alone isn't enough: the pen only authorizes the button service for a bond made in pairing mode (Pro: hold the button; built-in pen: charge toggle).
- gts7xl-spen now drops the bond after 3 auth failures, toggles the charger before pairing, and re-claims the default agent. User held the button: connected, battery 20%.

## 2026-11-04: pen calibration
- gts7xl-pen-calibrate (GTK4, 4 targets) fitted x -16..26732, y -5..16703 (was 0..26750 x 0..16700). Applied as /etc/udev/hwdb.d/61-gts7xl-pen.hwdb; needs python-cairo.
- 3x3 recalibration: x 4..26754, y 10..16705. Edge residuals up to ~9-13 px with mixed signs (bottom corners opposite in y, right edge mid -13 x): non-linear, an affine matrix does not help. Hover fixed (0050): 0x80 in range, 0x10 tip, 0x01 leave.

## 2026-11-04: bad DT in 0046 (fixed)
- My `git commit -a` for 0046 swept in the uncommitted readback rail nodes (rb_*), which leave the panel dark/green and stop regulators-0 probing (ldo14/ldo9 suppliers missing). Every DTB built from the tree since had them; my test images used a saved DTB, so it showed only when the usbc-dp test rebuilt the DTB. 0046 regenerated without the DT part.

## 2026-11-04: USB-C (branch usbc-dp)
- Plan, protocol and full results: docs/usbc-dp-research.md. Patches 0051-0053 on the usbc-dp branch only.
- Works: forced host DTB + OTG VBUS by hand: unpowered hubs, sticks, mouse at 480M.
- Type-C driver: first attach works (host + sink, charges through the hub); replug fails because IRQ 156 storms and gets disabled (pre-existing, every boot). Edge trigger loses mailbox replies (-110).
- Next: find the re-asserting CCIC source, base on the S8+ driver, add a mailbox lock with charge-control.
- Green panel once with the HDMI hub attached at boot; plug hubs in after boot until known.

## 2026-11-07: installer black screen, speakers, slow KDE start
- Installer black screen since the DP patches: msm waits for the DP controller, whose chain (QMP combo PHY, PS5169, gpio-sbu-mux, max77705_usbc, aux bridges) was missing from the installer's /mods. assemble.sh now ships it.
- Speakers missing on a fresh install: audio-up raced PulseAudio's start. It now retries each load.
- KDE splash 32 s: PulseAudio's bluez5 module starts GStreamer, and libgstvulkan's init hangs ~30 s early in boot (it's fast later). A pulseaudio drop-in whitelists core/base/good plugins with its own registry. Splash is now 5 s.
- gts7xl-spen retries Pair/Connect every 5 s and keeps LE discovery running while the pen isn't connected; a stale bond after a reinstall makes this loop forever. To do: pair only on dock or on request.

## 2026-11-08: cover sleep and wake
- The Book Cover Keyboard sends POGO_ID_HALL packets: 3 = closed over the screen, 2 = open (folded behind also reads 2), 1 appears briefly while closing. The pogo driver reports SW_LID from them (patch 0062).
- gpio157 (stock flip-cover hall) never toggled with this cover. Its SW_LID node is gone (0063) because UPower follows only the first lid switch and so ignored the keyboard.
- Suspend aborted on dw9807 VCM (-ENXIO from writes to a runtime-suspended, unpowered lens). Fixed with pm_runtime_force_suspend/resume (0061).
- The pogo IRQ (gpio31, PDC 69) is a wakeup source while the keyboard is attached: opening the cover wakes the tablet.

## 2026-11-08: GNSS as a service, Waydroid kernel bits
- gnss/ builds gnss-hal and the libhardware_legacy stand-in for bionic with clang + lld, linked against generated stubs, so CI needs no Android files. Tested on the tablet: identical behaviour.
- gts7xl-gnss-extract builds /var/lib/gts7xl-gnss/root from super (vendor + system, runtime APEX payload) following DT_NEEDED from gpsd and the HAL: 33 files, 18 MB, 0.4 s. It refuses to rebuild while anything is mounted inside.
- gts7xl-gnss: Unix socket /run/gts7xl-gnss/nmea.sock (GeoClue `[network-nmea] nmea-socket`, conf.d drop-in). Starts gpsd + HAL on the first client, stops 15 s after the last; mirrors gpsd's power file onto TLMM 91 with gpioset. Verified: GeoClue connects, chip on/off. Indoors no fix in 45 s, so GeoClue used Wi-Fi/IP.
- GeoClue needs an agent for desktop apps: geoclue-demo-agent autostarts but needs libnotify (now installed).
- Kernel: ANDROID_BINDER_IPC + BINDERFS (devices via binderfs), PSI, nftables NAT/masq/compat as modules. binderfs mounts on #83.
- Overlay copies left /usr, /etc and others at 775 (checkout umask 002), hence pacman's "directory permissions differ" warnings; installers now clear go-w on overlay dirs.
- One-off boot hang on 2026-11-08 (kernel #82 + GNSS DT): no "Run /init", stalled after 1.9 s; the same image booted fine next time. Watch for repeats.

## 2026-11-08: video codec, power profiles, Waydroid network
- Venus: mainline drops qcom,sm8250-venus from venus when CONFIG_VIDEO_QCOM_IRIS is set, so qcom_iris drives it (venus bind gave a silent -ENODEV from driver matching). Firmware venus.mdt + .b00-.b10, .b19 from apnhlos (firstboot video()). First iris load gave -ELOOP for venus.b19 on every firmware path, and later loads were fine; seen right after swapping a debug venus module, so not reproduced. Watch after a clean boot.
- Waydroid had no internet: netd needs IP_MULTIPLE_TABLES, legacy xtables (NETFILTER_XTABLES_LEGACY + IP(6)_NF_IPTABLES_LEGACY for filter/mangle/raw), owner/mark/quota/... matches, NFLOG, XFRM_USER. Then it works at full speed.
- KDE's power profile switch: tuned-ppd + gts7xl-power. PowerDevil only looks for a PPD service at startup.
- The iris -ELOOP was real, also on a clean boot: iris loads its firmware inside open() of the video node, so the firmware lookups nest in the open's path walk and share its symlink budget (MAXSYMLINKS 40). Each of up to 4 search paths per segment crosses /lib -> usr/lib, so by venus.b19 the budget is gone. Fix: firmware_class.path=/usr/lib/firmware on the kernel command line, a direct path without a symlink. 1080p round trip clean afterwards, no -40.
- CDSP: patch 0066, firmware cdsp.* from apnhlos (firstboot video()); FASTRPC_IOCTL_INIT_ATTACH succeeds on /dev/fastrpc-cdsp.
## 2026-12-06: suspend, ADSP held awake by speaker playback
- Kernel 7.4.0-rc5-gts7xl-1. Sleep helpers (gts7xl-sleep hook, gts7xl-audio-sleep) were missing on this rootfs (image predates them): installed by hand, still aosd/cxsd/ddr 0. SLPI crashes on resume when the hook stops sensord (sensor_process fatal, auto-recovers).
- Bisected with audio-up disabled at boot (drop-in, removed again), qcom_stats adsp after each step, 10 s windows:
  * DSPs only, q6/apr modules, card, mixer routes: ADSP sleeps 100 %.
  * 1 s capture (hw:0,1, VA macro): ADSP sleeps again afterwards.
  * 1 s speaker playback (hw:0,0, MultiMedia1 -> PRIMARY_TDM_RX_0 -> cs35l41 x4): ADSP never sleeps again, until reboot. Same with the amps runtime-suspended, and with the card and q6 modules unloaded.
  * No IPC traffic to the ADSP afterwards (held, not woken). No LPASS clock in the clk tree held; VA macro/LPI votes drop correctly (clk_summary read earlier was stale).
- Tried: BE .shutdown that sets PRI_TDM_IBIT to 0 (same as Val Packett's "ASoC: qcom: sm8250: shut down MI2S/TDM AFE port clocks", v2 5/6, which fixes the same symptom on SM8350 MI2S). On our TDM path: no change. q6afe vote-handle fix (v2 1/6) is already in 7.4. Shutdown order is port stop -> clock off; command accepted.
- Kona firmware has no DSPPM (624) or sysmon (634) SMEM items, only 606/613 sleep stats (scratchpad dspstats.ko), so the SM8550 method (retroforge #46: sysmon sleep latency -> QSH BLE hub) doesn't apply; no qsh_ble in our ADSP/SLPI firmware.
- Stopping the ADSP via remoteproc with LPASS clients loaded hard-resets the tablet (same as retroforge's report).
- Others: pocknix (Retroid Pocket 5, SM8250) gets bi_tcxo to 0 with camcc + dsi_phy fixes (we have both as 0075/0077), still cxsd 0; their maintainer: "ADSP is the last thing keeping CX up on sm8250", nobody has full collapse on SM8250 yet. SM8550 needed LPI pinctrl pm_runtime_force_suspend across system sleep (lore 2026-11-12) for CX; port that too.
- Next: what stays on in the ADSP after TDM playback (LPAIF/TDM HW state, port slot-mapping/custom header params, cs35l41 TDM TX return lane); try playback through a different BE (MI2S) to tell TDM from RX in general; LPI force-suspend patch; SLPI (sensord streams keep it awake).
- 2026-12-06 kernel gts7xl-18 (CI run 47583986328, 0101-0103): ADSP now sleeps in suspend (~63 s of 60 s test, was 0). aosd/cxsd/ddr still 0. Next blocker: SLPI only 3.5 s asleep + sensor_process crash on resume (hook kills sensord). Fix: stop sensor streams cleanly before sleep, retest.

## 2026-12-06 later: suspend, apps side cleaned up, CX still not collapsing

- SLPI crash on resume fixed: the SLPI calls the sensor file service (`gts7xl-sensord-fs`, FastRPC reverse calls) during suspend; frozen, sensor_process crashed. gts7xl-sleep now stops it with the sensor streams. 60 s suspend: ADSP 62 s, SLPI 59.7 s, CDSP asleep, no crash; sensors come back.
- 10 min suspend with all three DSPs asleep the whole time: 27.5 mAh = 164 mA, aosd/cxsd/ddr 0. Stock One UI sleeps at 15-30 mA.
- Measuring: dmesg time and `sleep` stop in s2idle (sleeptest.sh now waits on suspend_stats/success).
- What Linux really asks for in s2idle (print inside rpmh_flush, tools/sleep-debug/rpmh-sus-debug.diff): cx.lvl=2, mx.lvl=2 left. Snapshots from notifiers ran before suspend_noirq and showed stale xo/cx/mmcx votes.
  * genpd keeps performance states through system suspend: UFS (runtime active) and camcc/dispcc (required-opps, no runtime PM) held CX/MMCX at 64. Patch 0105 drops/restores them in genpd_finish_suspend/resume.
  * rpmhpd votes CX at its enable corner (index 2, first level >= MIN_SVS) while the CX genpd is on, and CX stays on because gcc GDSCs (ufs_card, hlos1_vote_mmnoc_*) are pinned: gcc and gpucc never reach sync_state, blocked by `3d6a000.gmu` (msm uses the node without binding a driver). Same bug as portareos #505 (SM8550), fixed there with Akhil P Oommen's RFT "drm/msm: Attach a driver to GMU" (5 patches); with that plus PCIe/LPASS fixes they reached cxsd/aosd/ddr at 23 mA. Forcing genpd sync (tools/sleep-debug/gsync) here: sleep set fully empty (no xo/cx/mx/mmcx/BCM), but aosd/cxsd still 0. Next: real `printf 1 > .../state_synced` for gcc+gpucc (also releases bootloader clocks), then the GMU driver series.
- 0104 (from armada 0568): CPU DDR votes active-only. No change in counters on its own.
- Ruled out this round: QDSS clock off via QMP, volt_flr zero_temp off (cx/mx/ebi), XO clock buffers (lnbclk/rfclk/divclk) off in sleep (stock never votes them either), regulator sleep modes like stock (LPM): no drain change at 164 mA. ddr.lvl/qphy.lvl sleep 0 crashed in suspend (stock doesn't vote them).
- Stock regulators: most LDOs `qcom,init-mode LPM`, S8C retention; our DT has every rail HPM/PWM forever. Worth porting later (needs UFS supplies in DT first: vcc L17A, vccq L6A, vccq2 S4A).
- Rerun with the apps side clean (genpd fix + real `printf 1 > state_synced` for gcc and gpucc): aosd/cxsd/ddr still 0, drain unchanged (164 mA). Display RSC mode 2 on top (ported into msm_mdss runtime PM): entry/exit work, still 0, and on wake only half the panel came back: reverted. So the remaining holder is not the apps DRV and not the display RSC. Left: subsystems stock boots and we don't (IPA, SPSS, NPU, CVP, Venus), now testable since all three DSPs sleep.
