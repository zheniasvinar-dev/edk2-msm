// SPDX-License-Identifier: LGPL-3.0-or-later
// Board profile for the existing Renegade SimpleInit/LVGL menu.
#include <Library/UefiBootManagerLib.h>
#include <Library/BaseLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/UsbIo.h>
#include <Protocol/LaurelPmic.h>
#include "boot.h"
#include "confd.h"

#if LAUREL_USB_ENABLE
extern EFI_STATUS LaurelUsbHostPrepare(VOID);
extern EFI_STATUS LaurelUsbHostCleanup(VOID);
extern EFI_STATUS LaurelUsbNativeStart(VOID);
extern EFI_STATUS LaurelUsbNativeReport(VOID);
STATIC boot_main *mOriginalUefiOption;
STATIC VOID WaitForUsbDiagnostic(VOID) {
  EFI_HANDLE *Handles = NULL;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Input;
  EFI_USB_IO_PROTOCOL *Io;
  EFI_INPUT_KEY Key;
  EFI_STATUS Status;
  EFI_TPL OldTpl;
  UINTN Count = 0, I, Pass, Tick = 0;
  BOOLEAN IsUsb;
  Print(L"[USB] Diagnostic pause: arrows/letters print USB key codes.\n");
  Print(L"[USB] Volume Up refreshes device/port diagnostics.\n");
  Print(L"[USB] Power or Escape returns to menu; Windows will not start.\n");
  // Enumerate again every second to include devices attached during this test.
  // Resolve and consume under TPL_NOTIFY: a hub disconnect cannot invalidate
  // the input protocol between HandleProtocol and ReadKeyStroke.
  for (;;) {
    if (Tick++ % 50 == 0) {
      if (Handles != NULL) FreePool(Handles);
      Handles = NULL; Count = 0;
      Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleTextInProtocolGuid,
                                      NULL, &Count, &Handles);
      if (EFI_ERROR(Status)) Count = 0;
      if (Count == 0) {
        Print(L"[USB] No input handles; returning to menu.\n");
        if (Handles != NULL) FreePool(Handles);
        gBS->Stall(3000000);
        return;
      }
      if (Tick == 1) for (I = 0; I < Count; I++) {
        OldTpl = gBS->RaiseTPL(TPL_NOTIFY);
        if (!EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleTextInProtocolGuid,
                                          (VOID **)&Input))) Input->Reset(Input, FALSE);
        gBS->RestoreTPL(OldTpl);
      }
    }
    // Poll USB keyboard handles first, then board inputs. The console splitter
    // is skipped so a USB key is not mislabeled as a physical-button event.
    for (Pass = 0; Pass < 2; Pass++) for (I = 0; I < Count; I++) {
      OldTpl = gBS->RaiseTPL(TPL_NOTIFY);
      IsUsb = !EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiUsbIoProtocolGuid, (VOID **)&Io));
      Status = gBS->HandleProtocol(Handles[I], &gEfiSimpleTextInProtocolGuid, (VOID **)&Input);
      if (!EFI_ERROR(Status) && Input != gST->ConIn && IsUsb == (Pass == 0))
        Status = Input->ReadKeyStroke(Input, &Key);
      else Status = EFI_NOT_READY;
      gBS->RestoreTPL(OldTpl);
      if (EFI_ERROR(Status)) continue;
      if (IsUsb) Print(L"[USB KEY] scan=%04x unicode=%04x\n", Key.ScanCode, Key.UnicodeChar);
      if (!IsUsb && Key.ScanCode == SCAN_UP) LaurelUsbNativeReport();
      if (Key.ScanCode == SCAN_ESC || (!IsUsb && Key.UnicodeChar == CHAR_CARRIAGE_RETURN)) {
        if (Handles != NULL) FreePool(Handles);
        return;
      }
    }
    gBS->Stall(20000);
  }
}
STATIC int RunUsbDiagnostic(VOID) {
  EFI_HANDLE *Handles = NULL;
  EFI_SIMPLE_TEXT_INPUT_PROTOCOL *Input;
  EFI_INPUT_KEY Key;
  UINTN Count = 0, I;
  EFI_STATUS Status;
  Print(L"[USB DIAGNOSTIC ONLY - WINDOWS WILL NOT START]\n");
  Status = LaurelUsbHostCleanup();
  if (!EFI_ERROR(Status)) Status = LaurelUsbHostPrepare();
  Print(L"[USB] Final preparation status: %r\n", Status);
  Print(L"[USB] Keep this screen for diagnostics.\n");
  Print(L"[USB] Power/Enter or both volume buttons returns to the menu.\n");
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleTextInProtocolGuid,
                                  NULL, &Count, &Handles);
  if (EFI_ERROR(Status) || Count == 0) {
    if (Handles != NULL) FreePool(Handles);
    gBS->Stall(30000000);
    LaurelUsbHostCleanup();
    return -1;
  }
  // Discard the Enter used to launch this entry, including buffered copies in
  // console splitters. The board input driver re-arms only after key release.
  for (I = 0; I < Count; I++) {
    if (!EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleTextInProtocolGuid,
                                      (VOID **)&Input)) && Input->Reset != NULL)
      Input->Reset(Input, FALSE);
  }
  for (;;) {
    for (I = 0; I < Count; I++) {
      if (EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleTextInProtocolGuid,
                                        (VOID **)&Input))) continue;
      if (EFI_ERROR(Input->ReadKeyStroke(Input, &Key))) continue;
      if (Key.UnicodeChar == CHAR_CARRIAGE_RETURN || Key.ScanCode == SCAN_ESC) {
        FreePool(Handles);
        Status = LaurelUsbHostCleanup();
        return EFI_ERROR(Status) ? -1 : 0;
      }
    }
    gBS->Stall(20000);
  }
}
STATIC int RunUsbOption(boot_config *Config) {
  int Result;
  if (strcmp(Config->ident, "usb-diagnostics") == 0) return RunUsbDiagnostic();
  if (strcmp(Config->ident, "usb-menu") == 0) {
    EFI_STATUS Status = LaurelUsbHostCleanup();
    if (!EFI_ERROR(Status)) Status = LaurelUsbHostPrepare();
    if (!EFI_ERROR(Status)) Status = LaurelUsbNativeStart();
    Print(L"[USB] Menu keyboard preparation: %r\n", Status);
    // Keep results visible even when the schedule failed or no device bound.
    // This local GUI action cannot fall through into Windows boot.
    LaurelUsbNativeReport();
    WaitForUsbDiagnostic();
    if (EFI_ERROR(Status)) {
      EFI_STATUS CleanupStatus = LaurelUsbHostCleanup();
      Print(L"[USB] Native failure cleanup: %r\n", CleanupStatus);
      return -1;
    }
    return 0; // Host stays active while the menu/tools consume keyboard input.
  }
  bool Usb = strcmp(Config->ident, "winpe-usb") == 0 ||
    confd_get_boolean_base(Config->key, "laurel_usb_host", false);
  Print(L"[USB] Selected %a; host preparation=%a\n", Config->ident, Usb ? "ON" : "OFF");
  // Retry an earlier unconfirmed OTG disable before allowing another OS launch.
  // A failed cleanup leaves the ACPI node hidden and must not be ignored.
  EFI_STATUS Cleanup = LaurelUsbHostCleanup();
  if (EFI_ERROR(Cleanup)) {
    Print(L"[USB] Cleanup still incomplete: %r\n", Cleanup);
    gBS->Stall(8000000);
    return -1;
  }
  if (Usb) {
    EFI_STATUS Status = LaurelUsbHostPrepare();
    if (EFI_ERROR(Status)) {
      Print(L"[USB] Preparation stopped: %r\n", Status);
      gBS->Stall(8000000);
      return -1;
    }
  }
  Result = mOriginalUefiOption(Config);
  if (Usb) {
    Cleanup = LaurelUsbHostCleanup();
    if (EFI_ERROR(Cleanup)) {
      Print(L"[USB] Boot returned with incomplete USB cleanup: %r\n", Cleanup);
      gBS->Stall(8000000);
      return -1;
    }
  }
  return Result;
}
#endif

STATIC VOID AddEntry(CHAR8 *Id, CHAR8 *Description, boot_mode Mode, CHAR8 *Icon) {
  boot_config Config = {.mode = Mode, .show = true, .enabled = true,
    .replace = true, .save = false};
  strcpy(Config.ident, Id);
  strcpy(Config.desc, Description);
  strcpy(Config.icon, Icon);
  boot_create_config(&Config, NULL);
}

STATIC VOID AddFileEntry(CHAR8 *Id, CHAR8 *Description, CHAR8 *Icon,
    CHAR16 *FileName, CHAR16 *Options, UINT32 OptionsSize) {
  EFI_HANDLE *Handles = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root, *File;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_BOOT_MANAGER_LOAD_OPTION Option;
  EFI_STATUS Status;
  UINTN Count = 0, I;
  CHAR16 WideDescription[128];
  CHAR8 Key[128];
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
    NULL, &Count, &Handles);
  if (EFI_ERROR(Status)) return;
  for (I = 0; I < Count; I++) {
    Status = gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR(Status)) continue;
    if (EFI_ERROR(Fs->OpenVolume(Fs, &Root))) continue;
    Status = Root->Open(Root, &File, FileName, EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR(Status)) File->Close(File);
    Root->Close(Root);
    if (EFI_ERROR(Status)) continue;
    Path = FileDevicePath(Handles[I], FileName);
    if (Path == NULL) break;
    AsciiStrToUnicodeStrS(Description, WideDescription, ARRAY_SIZE(WideDescription));
    Status = EfiBootManagerInitializeLoadOption(&Option, LoadOptionNumberUnassigned,
      LoadOptionTypeBoot, LOAD_OPTION_ACTIVE, WideDescription, Path, (UINT8 *)Options, OptionsSize);
    FreePool(Path);
    if (EFI_ERROR(Status)) break;
    Status = EfiBootManagerAddLoadOptionVariable(&Option, MAX_UINTN);
    if (!EFI_ERROR(Status)) {
      AddEntry(Id, Description, BOOT_UEFI_OPTION, Icon);
      AsciiSPrint(Key, sizeof(Key), "boot.configs.%a.extra.option", Id);
      confd_set_integer(Key, Option.OptionNumber);
    }
    EfiBootManagerFreeLoadOption(&Option);
    break;
  }
  FreePool(Handles);
}

VOID LaurelMenuDefaults(VOID) {
#if LAUREL_USB_ENABLE
  LaurelUsbHostCleanup();
#endif
  // First integration deliberately waits for input and cannot time out to an OS.
  // Disable unrestricted EFI probing: expose only known paths and builtins.
  confd_delete("boot.configs");
  confd_delete("boot.current");
  confd_delete("lua.on_post_startup");
  confd_set_boolean("boot.uefi_probe", false);
  confd_set_boolean("boot.uefi_bootmenu", false);
  confd_set_integer("boot.timeout", -1);
#if LAUREL_USB_ENABLE
#if LAUREL_NATIVE_UFS_ENABLE
  confd_set_string("boot.default", "winpe-usb");
#else
  confd_set_string("boot.default", "usb-menu");
#endif
#else
  confd_set_string("boot.default", "shell");
#endif
  confd_set_boolean("gui.dark", true);
  confd_set_integer("gui.rotate", 0);
  confd_set_integer("gui.dpi", 286);
}

VOID LaurelMenuProfile(VOID) {
  STATIC CHAR16 LinuxOptions[] =
    L"acpi=force maxcpus=1 nokaslr efi=debug,noruntime "
    L"earlycon=efifb keep_bootcon console=tty0 loglevel=8 ignore_loglevel "
    L"clk_ignore_unused pd_ignore_unused panic=0 rdinit=/init arm_smccc.force_legacy "
    L"initrd=\\EFI\\LaurelLinux\\legacy-initrd\\initrd.cpio.gz";
  CHAR8 ShellGuid[40];
  AsciiSPrint(ShellGuid, sizeof(ShellGuid), "%g", &gUefiShellFileGuid);
  AddEntry("shell", "UEFI Shell", BOOT_EFI, "@bootitem-uefi-bootitem");
  confd_set_string("boot.configs.shell.extra.efi_fv_guid", ShellGuid);
#if LAUREL_NATIVE_UFS_ENABLE
  AddFileEntry("winpe", "Windows Boot Manager", "@bootitem-windows",
#else
  AddFileEntry("winpe", "Windows PE ARM64", "@bootitem-windows",
#endif
    L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", NULL, 0);
  AddFileEntry("linux", "Linux diagnostic (RAM only)", "@bootitem-linux",
    L"\\EFI\\LaurelLinux\\legacy-initrd\\linux.efi", LinuxOptions, sizeof(LinuxOptions));
#if LAUREL_USB_ENABLE
  AddEntry("usb-menu", "Enable USB keyboard in menu", BOOT_UEFI_OPTION,
    "@bootitem-uefi-bootitem");
  confd_set_boolean("boot.configs.usb-menu.extra.laurel_menu_action", true);
  AddEntry("usb-diagnostics", "USB diagnostics (no Windows)", BOOT_UEFI_OPTION,
    "@bootitem-uefi-bootitem");
  confd_set_boolean("boot.configs.usb-diagnostics.extra.laurel_menu_action", true);
  if (boot_main_func[BOOT_UEFI_OPTION] != RunUsbOption) {
    mOriginalUefiOption = boot_main_func[BOOT_UEFI_OPTION];
    boot_main_func[BOOT_UEFI_OPTION] = RunUsbOption;
  }
  if (confd_get_type("boot.configs.winpe.extra.option") == TYPE_INTEGER) {
#if LAUREL_NATIVE_UFS_ENABLE
    AddEntry("winpe-usb", "Windows 10 Pro ARM64 + USB", BOOT_UEFI_OPTION, "@bootitem-windows");
#else
    AddEntry("winpe-usb", "Windows PE USB host test", BOOT_UEFI_OPTION, "@bootitem-windows");
#endif
    confd_set_integer("boot.configs.winpe-usb.extra.option",
      confd_get_integer("boot.configs.winpe.extra.option", 0x10000));
    confd_set_boolean("boot.configs.winpe-usb.extra.laurel_usb_host", true);
  }
#endif
  // Do not advertise Android/recovery while boot_b holds this test firmware.
  // No slot metadata writes or boot-image chainloading are implemented here.
  confd_set_boolean("boot.configs.recovery.show", false);
  confd_set_boolean("boot.configs.edl.show", false);
  confd_set_boolean("boot.configs.continue.show", false);
  confd_set_boolean("boot.configs.uefi-bootmenu.show", false);
  confd_set_string("boot.configs.bootloader.desc", "Fastboot (reset support unverified)");
  confd_set_string("boot.configs.poweroff.desc", "Power off (reset support unverified)");
}
