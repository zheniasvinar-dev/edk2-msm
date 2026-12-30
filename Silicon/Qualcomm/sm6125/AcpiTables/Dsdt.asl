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
            // for USBXHCI post-reset _DSM Function 1 (re-applies Host mode, GUCTL REFCLKPER=52ns + USBHSTINAUTORETRYEN,
            // GFLADJ=0x8C80C8A0 for 19.2 MHz SOF, 8-bit UTMI USBTRDTIM=9, STAR 9001415732, and PIPE3 host flags).
            OperationRegion (DWCR, SystemMemory, 0x04E0C110, 0x524)
            Field (DWCR, DWordAcc, NoLock, Preserve) {
                GCTL, 32,
                Offset (0x0C),
                GUC1, 32,
                Offset (0x1C),
                GUCT, 32,
                Offset (0x8C),
                GUC2, 32,
                Offset (0xF0),
                PHYC, 32,
                Offset (0x1B0),
                PIPC, 32,
                Offset (0x520),
                GFLA, 32
            }
            OperationRegion (QSCR, SystemMemory, 0x04EF8808, 0x24)
            Field (QSCR, DWordAcc, NoLock, Preserve) {
                QGEN, 32,
                Offset (0x20),
                QCGC, 32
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
                                PHYC = ((PHYC & 0xFFFFC2B7) | 0x00002400)
                                PIPC = ((PIPC & 0xFFFDFFFF) | 0x030C0000)
                                GUCT = ((GUCT & 0x003FFFFF) | 0x0D00C000)
                                GUC1 = (GUC1 | 0x01038000)
                                GUC2 = (GUC2 | 0x00004000)
                                GFLA = 0x8C80C8A0
                                GCTL = ((GCTL & 0xFFFFCFFF) | 0x00001001)
                                QCGC = (QCGC | 0x00000018)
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
