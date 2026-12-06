#!/bin/bash
# sleeptest.sh [seconds]: one suspend with rpmh tracing; results in /tmp/st/
S=${1:-40}; O=/tmp/st; rm -rf $O; mkdir -p $O
T=/sys/kernel/tracing; Q=/sys/kernel/debug/qcom_stats
echo 0 > $T/tracing_on; echo > $T/trace; echo 16384 > $T/buffer_size_kb
echo 1 > $T/events/rpmh/enable 2>/dev/null
for s in aosd cxsd ddr adsp cdsp slpi; do echo "$s $(tr '\n' ' ' < $Q/$s)"; done > $O/stats.before
cp /proc/interrupts $O/irq.before
cat /sys/kernel/debug/wakeup_sources > $O/ws.before
cat /sys/class/power_supply/max170xx_battery/charge_now > $O/cc.before
date +%s > $O/t.before
dmesg -c > /dev/null
echo 1 > $T/tracing_on
N=$(cat /sys/power/suspend_stats/success)
rtcwake -m no -s $S >/dev/null
systemctl suspend
until [ $(cat /sys/power/suspend_stats/success) -gt $N ]; do sleep 1; done; sleep 2
echo 0 > $T/tracing_on
cat /sys/class/power_supply/max170xx_battery/charge_now > $O/cc.after
date +%s > $O/t.after
for s in aosd cxsd ddr adsp cdsp slpi; do echo "$s $(tr '\n' ' ' < $Q/$s)"; done > $O/stats.after
cp /proc/interrupts $O/irq.after
cat /sys/kernel/debug/wakeup_sources > $O/ws.after
cat $T/trace > $O/trace
cat /sys/power/pm_wakeup_irq > $O/wakeirq 2>&1
dmesg > $O/dmesg
echo done > $O/done
