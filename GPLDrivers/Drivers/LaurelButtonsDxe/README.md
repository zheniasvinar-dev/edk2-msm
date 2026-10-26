# Mi A3 physical keys

GPL-2.0-only; observer transaction and APID-selection logic follows Qualcomm's
Linux Foundation SPMI driver, not a binary keypad driver from another phone.

Sources at selurvedu/msm-4.14_kernel_xiaomi_laurel_sprout commit
`d3766fc8cda2d96de2850faa9ce58e5a37ea9f9c`:

- `drivers/spmi/spmi-pmic-arb.c`: v5 map at core+0x900, EE ownership at
  cnfg+0x700, observer stride0x80, EXT_READL/status/read-data registers.
- `drivers/input/misc/qpnp-power-on.c`: PON+0x10, Power bit0, Resin bit1,
  asserted high. Device live DT maps both keys to SID0 PM6125 PON@800.
- `drivers/pinctrl/qcom/pinctrl-spmi-gpio.c`: GPIO register stride0x100,
  input status at+0x10 bit0. Live DT maps active-low VolumeUp to GPIO5.
- Actual captured recovery dmesg: arbiter v5 revision0x50010000.
- Live FDT: core=0x1c40000, cnfg=0x1c0a000, observer=0x3e00000, EE0.

Default GUI builds issue only observer READ commands. Interrupt masks, GPIO
mode/pull, reset timers and power rails are inherited. `--usb-experiment` also
exposes the restricted LaurelPmic protocol: it may change PMI632 SID2 register
0x1140 bit0, after Type-C source/attachment/debounce and EE ownership checks,
with bounded status polling and readback. There is no general PMIC-write API.
Unknown revision, absent PPID, denied read or timeout rejects/stops input.
The driver requires all keys to be released before arming and emits one event
per debounced press. VolumeUp/Down -> scan Up/Down; Power -> Enter.
Both volume buttons -> Escape/Back, with no selection motion during release.
All keys must be released after that chord before another press is accepted.

v21 navigation/Power and the tools screen were confirmed by the owner.
The new Back chord still requires a hardware observation.
