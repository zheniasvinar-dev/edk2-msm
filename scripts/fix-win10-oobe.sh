#!/usr/bin/env bash
set -euo pipefail

# Locate Mi A3 USB Rescue (18d1:d001) and ensure network interface is UP with 172.16.42.2/24
USB_DEV=""
for d in /sys/bus/usb/devices/*; do
  if [ -f "$d/idVendor" ] && [ "$(cat "$d/idVendor" 2>/dev/null)" = "18d1" ] && [ "$(cat "$d/idProduct" 2>/dev/null)" = "d001" ]; then
    USB_DEV="$d"
    break
  fi
done
[ -n "$USB_DEV" ] || { echo "ERROR: Mi A3 USB Rescue (18d1:d001) not found on USB." >&2; exit 1; }
echo "Found USB Rescue at $USB_DEV"

[ "$(cat "$USB_DEV/bConfigurationValue" 2>/dev/null)" = "1" ] || echo 1 > "$USB_DEV/bConfigurationValue" || true
sleep 1

# Find ONLY the network interface belonging to this USB device (never eno1!)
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
echo "USB network interface ready: $NET_IF ($(ip -br addr show "$NET_IF"))"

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

EXP_OUT=$(rescue_cmd "expose win")
echo "$EXP_OUT"
echo "$EXP_OUT" | grep -q "Exposed /dev/" || { echo "ERROR: expose win failed!" >&2; exit 1; }

BLK=$(lsblk -ndo NAME,MODEL | awk '/File-Stor Gadget/{print "/dev/"$1; exit}')
[ -b "$BLK" ] || { echo "ERROR: File-Stor Gadget block device not found" >&2; exit 1; }
BN_BLK=$(basename "$BLK")
echo 1 > "/sys/block/$BN_BLK/device/rescan" 2>/dev/null || true
# Poll until SCSI capacity becomes non-zero
SIZE=0
for i in $(seq 1 20); do
  SIZE=$(cat "/sys/block/$BN_BLK/size" 2>/dev/null || echo 0)
  [ "$SIZE" -gt 0 ] && break
  sleep 0.25
done
[ "$SIZE" -gt 0 ] || { echo "ERROR: $BLK size stayed 0 after expose win" >&2; exit 1; }
echo "Block device $BLK ready (sectors=$SIZE)"

MNT=/tmp/mia3-win
TMPH=/tmp/mia3-hives
mkdir -p "$MNT" "$TMPH"
umount "$MNT" 2>/dev/null || true

# Clean dirty NTFS journal if Windows was hard-rebooted
ntfsfix -d "$BLK"
mount -t ntfs-3g "$BLK" "$MNT"
trap 'sync; umount "$MNT" 2>/dev/null || true; rm -rf "$TMPH"' EXIT

# Copy hives & logs to backup + local tmpfs/ext4 (avoids FUSE ENOTSUP in libhivex)
CFG="$MNT/Windows/System32/config"
for f in SYSTEM SYSTEM.LOG1 SYSTEM.LOG2 SOFTWARE SOFTWARE.LOG1 SOFTWARE.LOG2; do
  [ -f "$CFG/$f" ] && [ ! -f "$CFG/$f.pre-v46-oobe" ] && cp "$CFG/$f" "$CFG/$f.pre-v46-oobe" || true
done
cp -f "$CFG/SYSTEM" "$TMPH/SYSTEM"
cp -f "$CFG/SOFTWARE" "$TMPH/SOFTWARE"

python3 - "$TMPH" <<'PY'
import hivex, struct, sys
from pathlib import Path

tmph = Path(sys.argv[1])
h = hivex.Hivex(str(tmph / "SYSTEM"), write=True)

# 1. Dump ACPI & USB enumeration telemetry
cs = h.node_get_child(h.root(), "ControlSet001")
enum = h.node_get_child(cs, "Enum") if cs else None
acpi = h.node_get_child(enum, "ACPI") if enum else None
if acpi:
    print("Enumerated ACPI devices:", sorted(h.node_name(c) for c in h.node_children(acpi)))
    for dev in ("PNP0D10", "QCOM24A5"):
        n = h.node_get_child(acpi, dev)
        if n:
            for inst in h.node_children(n):
                vals = {h.value_key(v): h.value_value(v) for v in h.node_values(inst)}
                svc = vals.get("Service", (0, b""))[1].decode("utf-16le", "ignore").rstrip("\0")
                cf = struct.unpack("<I", vals["ConfigFlags"][1])[0] if "ConfigFlags" in vals else None
                print(f"  ACPI\\{dev}\\{h.node_name(inst)}: Service={svc!r} ConfigFlags={cf}")
usb = h.node_get_child(enum, "USB") if enum else None
print("Enumerated USB devices:", sorted(h.node_name(c) for c in h.node_children(usb)) if usb else "NONE")

# 2. Validate & update SYSTEM\Setup
setup = h.node_get_child(h.root(), "Setup")
assert setup, "SYSTEM\\Setup key missing"
for k in ("CmdLine", "SetupType", "OOBEInProgress", "SystemSetupInProgress", "SetupPhase"):
    v = h.node_get_value(setup, k)
    if v:
        t, d = h.value_value(v)
        val = struct.unpack("<I", d)[0] if t == 4 and len(d) == 4 else d.decode("utf-16le", "ignore").rstrip("\0")
        print(f"  SYSTEM\\Setup\\{k} = {val!r}")

# Explicitly point Windows Setup / windeploy / oobeldr to our Unattend.xml (highest search precedence)
h.node_set_value(setup, {
    "key": "UnattendFile",
    "t": 1,
    "value": ("C:\\Windows\\Panther\\Unattend.xml\0").encode("utf-16le"),
})

status = h.node_get_child(setup, "Status") or h.node_add_child(setup, "Status")
child = h.node_get_child(status, "ChildCompletion") or h.node_add_child(status, "ChildCompletion")
h.node_set_value(child, {"key": "setup.exe", "t": 4, "value": struct.pack("<I", 3)})
sysprep = h.node_get_child(status, "SysprepStatus") or h.node_add_child(status, "SysprepStatus")
h.node_set_value(sysprep, {"key": "GeneralizationState", "t": 4, "value": struct.pack("<I", 7)})
h.commit(None)

# Re-open read-only and verify every patched value
hv = hivex.Hivex(str(tmph / "SYSTEM"))
s = hv.node_get_child(hv.root(), "Setup")
st = hv.node_get_child(s, "Status")
assert struct.unpack("<I", hv.value_value(hv.node_get_value(hv.node_get_child(st, "ChildCompletion"), "setup.exe"))[1])[0] == 3
assert struct.unpack("<I", hv.value_value(hv.node_get_value(hv.node_get_child(st, "SysprepStatus"), "GeneralizationState"))[1])[0] == 7
uf = hv.value_value(hv.node_get_value(s, "UnattendFile"))[1].decode("utf-16le").rstrip("\0")
assert uf == r"C:\Windows\Panther\Unattend.xml", uf
print("Verified SYSTEM locally: setup.exe=3, GeneralizationState=7, UnattendFile=" + uf)

# 3. Ensure SOFTWARE ImageState = IMAGE_STATE_SPECIALIZE_RESEAL_TO_OOBE
h2 = hivex.Hivex(str(tmph / "SOFTWARE"), write=True)
n = h2.root()
for part in ("Microsoft", "Windows", "CurrentVersion", "Setup", "State"):
    c = h2.node_get_child(n, part)
    assert c, f"Missing SOFTWARE key component: {part}"
    n = c
h2.node_set_value(n, {
    "key": "ImageState",
    "t": 1,
    "value": ("IMAGE_STATE_SPECIALIZE_RESEAL_TO_OOBE\0").encode("utf-16le"),
})
h2.commit(None)
hv2 = hivex.Hivex(str(tmph / "SOFTWARE"))
n2 = hv2.root()
for part in ("Microsoft", "Windows", "CurrentVersion", "Setup", "State"):
    n2 = hv2.node_get_child(n2, part)
img_state = hv2.value_value(hv2.node_get_value(n2, "ImageState"))[1].decode("utf-16le").rstrip("\0")
assert img_state == "IMAGE_STATE_SPECIALIZE_RESEAL_TO_OOBE"
print("Verified SOFTWARE locally: ImageState=" + img_state)
PY

# Sync C:\Windows\Setup\State\State.ini and remove any stale cached Unattend\Unattend.xml
mkdir -p "$MNT/Windows/Panther" "$MNT/Windows/Setup/State"
rm -f "$MNT/Windows/Panther/Unattend/Unattend.xml"
printf '[State]\r\nImageState=IMAGE_STATE_SPECIALIZE_RESEAL_TO_OOBE\r\n' > "$MNT/Windows/Setup/State/State.ini"

# Write modern Windows 10 19045 ARM64 Unattend.xml:
# - Non-empty password ("1234") so Winlogon AutoLogon never deadlocks on Win10 22H2
# - No deprecated SkipMachineOOBE/SkipUserOOBE or Server-only HideLocalAccountScreen
cat > "$MNT/Windows/Panther/Unattend.xml" <<'XML'
<?xml version="1.0" encoding="utf-8"?>
<unattend xmlns="urn:schemas-microsoft-com:unattend">
  <settings pass="oobeSystem">
    <component name="Microsoft-Windows-International-Core" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <InputLocale>0409:00000409</InputLocale>
      <SystemLocale>en-US</SystemLocale>
      <UILanguage>en-US</UILanguage>
      <UserLocale>en-US</UserLocale>
    </component>
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <OOBE>
        <HideEULAPage>true</HideEULAPage>
        <HideOEMRegistrationScreen>true</HideOEMRegistrationScreen>
        <HideOnlineAccountScreens>true</HideOnlineAccountScreens>
        <HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>
        <NetworkLocation>Home</NetworkLocation>
        <ProtectYourPC>3</ProtectYourPC>
      </OOBE>
      <UserAccounts>
        <LocalAccounts>
          <LocalAccount wcm:action="add">
            <Password>
              <Value>1234</Value>
              <PlainText>true</PlainText>
            </Password>
            <Description>Mi A3 Administrator</Description>
            <DisplayName>zhenia</DisplayName>
            <Group>Administrators</Group>
            <Name>zhenia</Name>
          </LocalAccount>
        </LocalAccounts>
      </UserAccounts>
      <AutoLogon>
        <Password>
          <Value>1234</Value>
          <PlainText>true</PlainText>
        </Password>
        <Enabled>true</Enabled>
        <LogonCount>999</LogonCount>
        <Username>zhenia</Username>
      </AutoLogon>
      <TimeZone>FLE Standard Time</TimeZone>
    </component>
  </settings>
</unattend>
XML

# Copy patched hives back, remove stale transaction logs (already backed up), verify byte-for-byte
cp -f "$TMPH/SYSTEM" "$CFG/SYSTEM"
cp -f "$TMPH/SOFTWARE" "$CFG/SOFTWARE"
rm -f "$CFG/SYSTEM.LOG1" "$CFG/SYSTEM.LOG2" "$CFG/SOFTWARE.LOG1" "$CFG/SOFTWARE.LOG2" "$MNT/Windows/bootstat.dat"
sync
cmp "$TMPH/SYSTEM" "$CFG/SYSTEM"
cmp "$TMPH/SOFTWARE" "$CFG/SOFTWARE"
echo "Byte-for-byte hive copy verified!"

umount "$MNT"
trap - EXIT
rm -rf "$TMPH"
rescue_cmd "unexpose; sync"
echo "ALL_OOBE_FIXES_VERIFIED_AND_SYNCED"
