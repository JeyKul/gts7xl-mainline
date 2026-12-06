# Sleep debugging tools (SM8250, should carry over to other Qualcomm SoCs)

Out-of-tree debug modules and scripts used to find what keeps the SoC out of
CX collapse / AOSS sleep / DDR low power (`/sys/kernel/debug/qcom_stats/{cxsd,aosd,ddr}`).
Build against the running kernel's tree:

    make -C <kernel build dir> M=$PWD/<module> KSRC=<kernel source> modules

- `sleeptest.sh [seconds]`: one `systemctl suspend` with an RTC alarm. Writes
  `/tmp/st/` (qcom_stats, interrupts, wakeup sources, charge before/after, dmesg).
  It waits for `suspend_stats/success` to change: `sleep` and dmesg time both stop
  during s2idle, so don't trust either to measure how long it slept.
  Subsystem sleep time = qcom_stats "Accumulated Duration" delta / 19.2 MHz.
- `rpmh-sus-debug.diff`: kernel patch for `drivers/soc/qcom/rpmh.c` that prints
  the apps RPMh sleep set inside `rpmh_flush()` while a suspend is in progress.
  This is the only reliable view of what Linux asks for during s2idle; snapshots
  from notifiers run too early (before suspend_noirq).
- `rpmhpeek`: debugfs `rpmhpeek/votes` (Linux's RPMh vote cache, plus every cmd-db
  resource Linux never votes, i.e. still at the bootloader's vote), `tcs` (raw
  TCS registers; type 0 = sleep, 1 = wake, 2 = active), `snap`. `res.h` is
  generated from this tablet's cmd-db dump.
  WARNING: don't use `rpmh_read()` on this firmware: reading BCMs, ARCs or VRMs
  behaved like writing 0 and hard-reset the tablet.
- `rpmhvote votes=addr:sleep:wake,...` (hex): put sleep/wake votes into the RPMh
  cache (sent at the next flush). Careful: an LPM sleep vote on the UFS rails
  (L17A, L6A, S4A, S8C here) broke UFS after resume.
- `qmpsend msg="...;..."`: send AOP QMP messages through the ADSP node's qcom,qmp.
- `gsync`: run `of_genpd_sync_state()` for gcc and gpucc. The real fix is to let
  their sync_state happen (see NOTES.md, 2026-12-06 later); with modules, a quick
  test is `printf 1 > /sys/bus/platform/devices/100000.clock-controller/state_synced`
  (no newline, `echo` is refused).
