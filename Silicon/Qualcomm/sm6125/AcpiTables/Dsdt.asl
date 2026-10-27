// SPDX-License-Identifier: BSD-2-Clause-Patent
// Verified resources only; optional peripheral experiments default off.
DefinitionBlock ("Dsdt.aml", "DSDT", 2, "XIAOMI", "MIA36125", 1) {
    Scope (\_SB) {
#if LAUREL_NATIVE_UFS_ENABLE
        // Live DT SPI 0x164 (356) + 32 = GSIV 388. Recovery reports Edge.
        // PRP0001 describes a DT-compatible platform device; _CLS requests
        // the generic UFS class, not Qualcomm's 8996-specific INF settings.
        OperationRegion (UFSS, SystemMemory, 0x8FF70104, 4)
        Field (UFSS, DWordAcc, NoLock, Preserve) { UFRD, 32 }
        Device (UFS0) {
            Name (_HID, "PRP0001")
            Name (_UID, Zero)
            Name (_CLS, Package () { 0x01, 0x09, 0x01 })
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized) {
                If (UFRD == 0x55465349) { Return (0x0F) }
                Return (Zero)
            }
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x04804000, 0x3000)
                Interrupt (ResourceConsumer, Edge, ActiveHigh, Exclusive) { 388 }
            })
            Name (_DSD, Package () {
                ToUUID ("daffd814-6eba-4d8c-8a91-bc9bbf4aa301"),
                Package () { Package () { "compatible", "qcom,ufshc" } }
            })
        }
#endif
#if LAUREL_USB_ENABLE
        // Live DT: DWC3 xHCI register bank at 0x04e00000..0x04e07fff,
        // SPI255 => GSIV287. Only expose it after guarded host preparation.
        OperationRegion (USBS, SystemMemory, 0x8FF70100, 4)
        Field (USBS, DWordAcc, NoLock, Preserve) { UHRD, 32 }
        Device (XHC0) {
            Name (_HID, "PNP0D10")
            Name (_CID, "PNP0D10")
            Name (_UID, Zero)
            Name (_CCA, Zero)
            Method (_STA, 0, NotSerialized) {
                If (UHRD == 0x58484349) { Return (0x0F) }
                Return (Zero)
            }
            Name (_CRS, ResourceTemplate () {
                Memory32Fixed (ReadWrite, 0x04E00000, 0x8000)
                // Recovery: GICv3 hwirq287 Edge (not an assumed level IRQ).
                Interrupt (ResourceConsumer, Edge, ActiveHigh, Shared) { 287 }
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
