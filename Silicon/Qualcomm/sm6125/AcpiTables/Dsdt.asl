// SPDX-License-Identifier: BSD-2-Clause-Patent
// Verified resources only; optional peripheral experiments default off.
DefinitionBlock ("Dsdt.aml", "DSDT", 2, "XIAOMI", "MIA36125", 1) {
    Scope (\_SB) {
#if LAUREL_NATIVE_UFS_ENABLE
        // Live DT & /proc/iomem (Mi A3 SM6125):
        //   ufs_mem 0x04804000..0x04806FFF (0x3000)
        //   phy_mem 0x04807000..0x04807DB7 (0x0DB8)
        //   ufs_ice 0x04810000..0x04817FFF (0x8000)
        //   No other device overlaps 0x04804000..0x04817FFF (length 0x14000).
        // Live DT SPI 0x164 (356) + 32 = GSIV 388; upstream SM6125 DT: Level High.
        // v40/v41 proved inbox storufs.sys generic UfsInstall (FeatureFlags=0)
        // refuses to map ACPI MMIO and fails with SP_RETURN_BAD_CONFIG (0xC0000182).
        // QCOM24A5 selects inbox UfsQualcomm8996Install (FeatureFlags=0x40000000,
        // HSSeries=2), matching working Mu-Qcom SM6225 fog (0x04804000/0x14000/388).
        OperationRegion (UFSS, SystemMemory, 0x8FF70104, 4)
        Field (UFSS, DWordAcc, NoLock, Preserve) { UFRD, 32 }
        Device (UFS0) {
            Name (_HID, "QCOM24A5")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized) {
                If (UFRD == 0x55465349) { Return (0x0F) }
                Return (Zero)
            }
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x04804000, 0x14000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 388 }
            })
            Device (DEV0) {
                Method (_ADR, 0, NotSerialized) { Return (0x08) }
                Method (_RMV, 0, NotSerialized) { Return (Zero) }
            }
        }
#endif
#if LAUREL_USB_ENABLE
        // Live DT: DWC3 xHCI register bank at 0x04e00000..0x04e0ffff,
        // SPI255 => GSIV287. Upstream SM6125 DT & Mu-Qcom fog use Level High.
        // Only expose it after guarded host preparation (UHRD == 0x58484349).
        OperationRegion (USBS, SystemMemory, 0x8FF70100, 4)
        Field (USBS, DWordAcc, NoLock, Preserve) { UHRD, 32 }
        Device (XHC0) {
            // Live USBXHCI live-kernel dumps (BugCheck 0x144 / 0x1009) showed
            // generic PNP0D10 only received USBXHCI:ALL flags (0x0004002000000004).
            // Inbox C:\Windows\AppPatch\drvmain.sdb defines Qualcomm DWC3 3.x xHCI
            // and Root Hub quirks under ACPI\VEN_QCOM + DEV_0304 (no inbox INF
            // claims QCOM0304, so _CID PNP0D10 still binds inbox usbxhci.inf).
            Name (_HID, "QCOM0304")
            Name (_CID, "PNP0D10")
            Name (_UID, Zero)
            Name (_HRV, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized) {
                If (UHRD == 0x58484349) { Return (0x0F) }
                Return (Zero)
            }
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x04E00000, 0x10000)
                Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 287 }
            })
            // DWC3 global & QSCRATCH registers (within 0x04E00000..0x04E0FFFF so USBXHCI can also read DWC3_GSNPSID at +0xC120)
            // for USBXHCI post-reset _DSM Function 1 (exact live-working SM6125 Linux DWC3 host register parity:
            // GSBUSCFG0=0x2222000E, GSBUSCFG1=0x00001700, GCTL Host + DSBLCLKGTNG=0, GUCTL1=0x850C1802 without
            // parkmode disables, GUCTL REFCLKPER=52ns + USBHSTINAUTORETRYEN, GFLADJ=0x8C80C8A0, 8-bit UTMI USBTRDTIM=9,
            // and PIPE3 SUSPHY=1 so unused SS PHY stays suspended on HS-only Mi A3).
            OperationRegion (DWCR, SystemMemory, 0x04E0C100, 0x534)
            Field (DWCR, DWordAcc, NoLock, Preserve) {
                GSB0, 32,
                GSB1, 32,
                Offset (0x10),
                GCTL, 32,
                Offset (0x1C),
                GUC1, 32,
                Offset (0x2C),
                GUCT, 32,
                Offset (0x9C),
                GUC2, 32,
                Offset (0x100),
                PHYC, 32,
                Offset (0x1C0),
                PIPC, 32,
                Offset (0x530),
                GFLA, 32
            }
            OperationRegion (QSCR, SystemMemory, 0x04EF8808, 0x04)
            Field (QSCR, DWordAcc, NoLock, Preserve) {
                QGEN, 32
            }
            Method (_DSM, 4, Serialized) {
                If (Arg0 == ToUUID ("ce2ee385-00e6-48cb-9f05-2edb927c4899")) {
                    Switch (ToInteger (Arg2)) {
                        Case (0) {
                            If (ToInteger (Arg1) == Zero) {
                                // Functions 0 (query), 1 (post-reset host config), 6 (32-bit MMIO)
                                Return (Buffer (One) { 0x43 })
                            }
                            Return (Buffer (One) { 0x00 })
                        }
                        Case (1) {
                            If (UHRD == 0x58484349) {
                                GSB0 = 0x2222000E
                                GSB1 = 0x00001700
                                PHYC = ((PHYC & 0xFFFFC2B7) | 0x00002400)
                                PIPC = (PIPC | 0x030E0000)
                                GUCT = ((GUCT & 0x003FFFFF) | 0x0D00C000)
                                GUC1 = 0x850C1802
                                GUC2 = (GUC2 | 0x00004000)
                                GFLA = 0x8C80C8A0
                                GCTL = ((GCTL & 0xFFFFCFFE) | 0x00001000)
                                QGEN = (QGEN | 0x00000100)
                                Stall (5)
                                QGEN = (QGEN | 0x00000009)
                                Stall (5)
                                QGEN = (QGEN & 0xFFFFFEFF)
                            }
                            Return (Zero)
                        }
                        Case (6) {
                            Return (0x01)
                        }
                        Default {
                            Return (Buffer (One) { 0x00 })
                        }
                    }
                }
                Return (Buffer (One) { 0x00 })
            }
        }
#endif
#if defined(LAUREL_GUI_BOOT) && LAUREL_GUI_BOOT
        // FocalTech FT3518 touchscreen behind QUPv3 GENI I2C2 (0x04A88000, 0x4000).
        // LaurelTouchDxe powers 3.3V VDD (GPIO83), releases reset (GPIO87), enables
        // QUP0 SE2 clocks, probes FT3518 (0x38), quiesces GENI at ExitBootServices,
        // and publishes TCRD == 0x54434830 ("TCH0") only if hardware probe succeeded.
        OperationRegion (TCHS, SystemMemory, 0x8FF70108, 4)
        Field (TCHS, DWordAcc, NoLock, Preserve) { TCRD, 32 }
        Device (TCH0) {
            Name (_HID, "LAUR3518")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized) {
                If (TCRD == 0x54434830) { Return (0x0F) }
                Return (Zero)
            }
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x04A88000, 0x4000)
            })
        }
#endif
        Device (CP00) { Name (_HID, "ACPI0007") Name (_UID, 0) Name (_STA, 0x0F) }
        Device (CP01) { Name (_HID, "ACPI0007") Name (_UID, 1) Name (_STA, 0x0F) }
        Device (CP02) { Name (_HID, "ACPI0007") Name (_UID, 2) Name (_STA, 0x0F) }
        Device (CP03) { Name (_HID, "ACPI0007") Name (_UID, 3) Name (_STA, 0x0F) }
        Device (CP04) { Name (_HID, "ACPI0007") Name (_UID, 4) Name (_STA, 0x0F) }
        Device (CP05) { Name (_HID, "ACPI0007") Name (_UID, 5) Name (_STA, 0x0F) }
        Device (CP06) { Name (_HID, "ACPI0007") Name (_UID, 6) Name (_STA, 0x0F) }
        Device (CP07) { Name (_HID, "ACPI0007") Name (_UID, 7) Name (_STA, 0x0F) }
    }
}
