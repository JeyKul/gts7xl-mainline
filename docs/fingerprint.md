# Fingerprint reader

Status: works through fprintd (2026-12-25), shipped since 2026-12-26: kernel
patches 0114-0117, pacman packages `libfprint-gts7xl`, `fprintd-gts7xl` and
`gts7xl-fingerprint` in the [gts7xl] repo, installed by the installer.

## How it fits together

Samsung's own stack unchanged (stock `fingerprint.default.so`,
`libbauthserver`, `libbauthtzcommon`, `gatekeeper.mdfpp.so`) in a small
Android root; only `libQSEEComAPI.so` is replaced. Code in `fingerprint/`.

- Kernel (0114-0117): `qcom_scm` legacy QSEECOM calls (app load by physical
  address, send, listeners, log buffer, region notify), `/dev/gts7xl-qsee`
  (`gts7xl-qsee`, `region=1`: the DT `gts7xl,qsee-region` at 0xe0000000,
  40 MB, bridged once; TZ takes the 18 MB `securefp` image and its 2 MB
  commands only from there), `/dev/goodix_fp` (`samsung-gw9558-tz`: power
  gpio117, reset gpio127, SE7 clock, QUP wrapper 0 clocks, interconnects, CX).
- `gts7xl-fp-extract` (rootfs overlay) builds `/var/lib/gts7xl-fp/root` from
  the stock vendor/system images (Galaxy Companion's download, else super):
  the HAL and what it loads, VNDK, bionic. Run by `gts7xl-stock-blobs`. Exits
  78 when Samsung's HAL is not there.
- `gts7xl-fplegacy.service`: `fp-setup` mounts apnhlos (TAs), sec_efs
  (calibration, read-only), the templates in `/var/lib/gts7xl-fp/biometrics`
  and a small `/sys` into the root; `fplegacy` serves the HAL's QSEECom
  calls on `/dev/gts7xl-qsee` and holds the sensor power.
- `gts7xl-fpbridge.service`: one HAL session (`fp-hal`), lights the sensor
  (HBM + request 22) while a finger is on it, socket for libfprint's `gts7xl`
  driver (`FP_GTS7XL_BRIDGE`, fprintd drop-in).
- Overlays that draw the sensor spot: `gts7xl-fpspot-wl` (KDE, also the lock
  screen) and the GNOME Shell extension `fpspot@gts7xl`.
- PAM: sudo and polkit-1 try `pam_fprintd` first (`-auth`, harmless without
  fprintd); KDE's lock screen uses `kde-fingerprint`.

## Hardware

- **Sensor:** Goodix GW9558, an optical sensor under the display.
- **Bus:** SPI on QUP SE7 (gpio20-23). The bus belongs to TrustZone.
  - The application processor only switches the sensor's clock, power and reset.
  - Touching those four pins from Linux resets the SoC. That's why the board
    device tree reserves them (`gpio-reserved-ranges = <20 4>`).
- **No sensor data on the Linux side:** images, matching and templates all stay
  inside TrustZone. Samsung's trusted application (TA) is the only code that
  talks to the sensor.

## What Android does

These notes come from an enrollment under Android 15 (a One UI based ROM)
with root, on 2026-11-07. Enrollment progressed normally. The logcat and dmesg
captures are kept locally; they are not in this repository.

### Kernel interfaces

- **`/dev/goodix_fp`:** Samsung's `fps_gw9558` driver. The ioctls seen during
  enrollment:

  | ioctl | Use |
  |---|---|
  | `GF_IOC_ENABLE_SPI_CLK` | votes the SPI clock (25 MHz) for TrustZone, in cycles of about 0.5 s during a capture |
  | `GF_IOC_DISABLE_SPI_CLK` | releases the vote |
  | `GF_IOC_ENABLE_POWER` | sensor power on |
  | `GF_IOC_DISABLE_POWER` | sensor power off |
  | `GF_IOC_RESET` | resets the sensor |

  The driver's debug line reads `ldo: 1, sleep: 1, tz: 1 type: GW9558`.
- **`/dev/qseecom`:** Qualcomm's downstream interface for loading and calling
  TrustZone apps.
  - The TAs `fingerpr` and `securefp` come from `/vendor/firmware_mnt/image`
    (the modem firmware partition).
  - `authhat` loads briefly during enrollment
    (`qseecom_load_app: App with id 38 (authhat)`).
- **`/dev/ion`:** the shared buffers between Android and the TA.

### Userspace

- **Service:** `vendor.samsung.hardware.biometrics.fingerprint@3.0-service`,
  which loads the legacy HAL `fingerprint.default.so`.
- **Libraries:**
  - `libQSEEComAPI.so`: QSEECOM client
  - `libbauthserver.so` and `libbauthtzcommon.so`: Samsung's `BAuth_*` API
  - `libgf_in_system_lib.so`: Goodix
- **Also running:** `qseecomd` (storage listeners, so the TA can save
  templates) and `vendor.qti.hardware.qseecom@1.0-service`.
- **Log tags:**
  - `bauth_service`
  - `bauth_FPBAuthService` (fpop / opcode)
  - `bauth_TLC_Communicator` (FP commands 0x2-0x4)
  - `bauth_FPGDXOPTBAuthSensorControl` (Goodix optical sensor control)

## What Linux would need

1. **Kernel: a `/dev/qseecom` with the downstream ABI.** It has to load an app
   from its `.mdt`/`.bXX` files, send commands and serve listeners, using
   dma-buf instead of ION. Mainline's `qcom_scm`/`qcomtee` do not provide this
   ABI. This port is most of the work.
2. **Kernel: a small `goodix_fp` character device** with the five ioctls above:
   clock vote, power and reset. The SPI bus stays TrustZone's.
3. **Userspace:**
   - `qseecomd` for the storage listeners.
   - The vendor HAL, driven outside Android the same way the GPS HAL is (see
     `gnss/hal.c`: a small bionic client in a root built from the tablet's
     own partitions).
   - A bridge from that client to fprintd, so PAM and the lock screen can use
     it.

Vendor code is acceptable here, because no native path exists: the sensor is
only reachable through Samsung's TA.

**Estimate:** weeks, mostly the qseecom port. The GPS work made the userspace
half easier: the bionic root, the stub-linked helpers and the
`libhardware_legacy` stand-in can all be reused.
