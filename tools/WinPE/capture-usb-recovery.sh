#!/system/bin/sh
# Read-only USB role/power baseline across cable changes. Output stays in RAM.
mkdir -p /tmp/laurel-usb-baseline
dmesg > /tmp/laurel-usb-baseline/dmesg-before.txt
i=0
while [ "$i" -lt 120 ]; do
    echo "SAMPLE $i UPTIME $(cat /proc/uptime)"
    for name in mode power_role data_role; do
        path=/sys/class/dual_role_usb/otg_default/$name
        [ ! -r "$path" ] || echo "$name=$(cat "$path")"
    done
    for name in present online voltage_now typec_mode typec_power_role scope boost_current; do
        path=/sys/class/power_supply/usb/$name
        [ ! -r "$path" ] || echo "usb.$name=$(cat "$path")"
    done
    i=$((i+1))
    sleep 1
done > /tmp/laurel-usb-baseline/role-power.txt
dmesg > /tmp/laurel-usb-baseline/dmesg-after.txt
cat /proc/bus/input/devices > /tmp/laurel-usb-baseline/input-devices.txt
