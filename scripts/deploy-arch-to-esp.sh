#!/usr/bin/env bash
set -euo pipefail
WORK=/mnt/old-linux/Codex/2026-10-25-autonomous-development-task-renegade-project-uefi
SRC="$WORK/artifacts/archlinux-arm-mia3/esp-files/EFI/ArchLinux"
[ -f "$SRC/arch-boot.img" ] && [ -f "$SRC/rootfs.img" ] || { echo "Missing Arch files in $SRC" >&2; exit 1; }

# Connect to Mi A3 USB Rescue (18d1:d001)
USB_DEV=""
for d in /sys/bus/usb/devices/*; do
  if [ -f "$d/idVendor" ] && [ "$(cat "$d/idVendor" 2>/dev/null)" = "18d1" ] && [ "$(cat "$d/idProduct" 2>/dev/null)" = "d001" ]; then
    USB_DEV="$d"; break
  fi
done
[ -n "$USB_DEV" ] || { echo "ERROR: Mi A3 USB Rescue (18d1:d001) not found on USB." >&2; exit 1; }
[ "$(cat "$USB_DEV/bConfigurationValue" 2>/dev/null)" = "1" ] || echo 1 > "$USB_DEV/bConfigurationValue" || true
sleep 1
NET_IF=$(ls "$USB_DEV":1.0/net 2>/dev/null | head -1 || true)
if [ -z "$NET_IF" ]; then
  BN=$(basename "$USB_DEV")
  echo "$BN:1.0" > /sys/bus/usb/drivers/cdc_ether/bind 2>/dev/null || \
  echo "$BN:1.0" > /sys/bus/usb/drivers/cdc_ncm/bind 2>/dev/null || true
  sleep 1.5
  NET_IF=$(ls "$USB_DEV":1.0/net 2>/dev/null | head -1 || true)
fi
[ -n "$NET_IF" ] || { echo "ERROR: No USB network interface under $USB_DEV:1.0/net" >&2; exit 1; }
ip link set "$NET_IF" up
ip -br addr show "$NET_IF" | grep -q 172.16.42 || ip addr add 172.16.42.2/24 dev "$NET_IF"

rescue_cmd() {
  python3 - "$1" <<'PY'
import socket, sys, time
s = socket.create_connection(("172.16.42.1", 23), timeout=5)
s.settimeout(0.5)
time.sleep(0.2)
try: s.recv(4096)
except Exception: pass
marker = "__END_RESCUE__"
s.sendall((sys.argv[1] + f"\necho {marker}\n").encode())
buf = b""
t0 = time.time()
while time.time() - t0 < 8:
    try:
        c = s.recv(4096)
        if not c: break
        buf += c
        if marker.encode() in buf: break
    except socket.timeout:
        if marker.encode() in buf: break
s.close()
print(buf.decode("utf-8", "replace"))
PY
}

EXP=$(rescue_cmd "unexpose && expose esp")
echo "$EXP"
echo "$EXP" | grep -q "Exposed /dev/" || { echo "ERROR: expose esp failed" >&2; exit 1; }

BLK=$(lsblk -ndo NAME,MODEL | awk '/File-Stor Gadget/{print "/dev/"$1; exit}')
[ -b "$BLK" ] || { echo "ERROR: File-Stor Gadget block device not found" >&2; exit 1; }
BN_BLK=$(basename "$BLK")
echo 1 > "/sys/block/$BN_BLK/device/rescan" 2>/dev/null || true
SIZE=0
for i in $(seq 1 20); do
  SIZE=$(cat "/sys/block/$BN_BLK/size" 2>/dev/null || echo 0)
  [ "$SIZE" -gt 0 ] && break
  sleep 0.25
done
[ "$SIZE" -gt 0 ] || { echo "ERROR: $BLK size stayed 0" >&2; exit 1; }

MNT=/tmp/mia3-esp
mkdir -p "$MNT"
umount "$MNT" 2>/dev/null || true
mount "$BLK" "$MNT"
trap 'sync; umount "$MNT" 2>/dev/null || true' EXIT

FREE_MB=$(df -m --output=avail "$MNT" | tail -1 | tr -d ' ')
echo "ESP free space: ${FREE_MB} MB"
[ "$FREE_MB" -ge 2500 ] || { echo "ERROR: Need >=2500 MB free on ESP, only ${FREE_MB} MB free" >&2; exit 1; }

mkdir -p "$MNT/EFI/ArchLinux"
echo "Copying arch-boot.img (22 MB) and rootfs.img (2.4 GB) to ESP..."
cp -v "$SRC/arch-boot.img" "$MNT/EFI/ArchLinux/arch-boot.img"
cp -v "$SRC/rootfs.img" "$MNT/EFI/ArchLinux/rootfs.img"
sync
sha256sum "$SRC/arch-boot.img" "$MNT/EFI/ArchLinux/arch-boot.img"
ls -lh "$MNT/EFI/ArchLinux/"
umount "$MNT"
trap - EXIT
rescue_cmd "unexpose; sync"
echo "ARCH_LINUX_ARM_DEPLOYED_TO_ESP_OK"
