// SPDX-License-Identifier: LGPL-3.0-or-later
// Board profile for the existing Renegade SimpleInit/LVGL menu.
#include <Library/UefiBootManagerLib.h>
#include <Library/BaseLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/SimpleFileSystem.h>
#include "boot.h"
#include "confd.h"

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
  // First integration deliberately waits for input and cannot time out to an OS.
  // Disable unrestricted EFI probing: expose only known paths and builtins.
  confd_delete("boot.configs");
  confd_delete("boot.current");
  confd_delete("lua.on_post_startup");
  confd_set_boolean("boot.uefi_probe", false);
  confd_set_boolean("boot.uefi_bootmenu", false);
  confd_set_integer("boot.timeout", -1);
  confd_set_string("boot.default", "shell");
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
  AddFileEntry("winpe", "Windows PE ARM64", "@bootitem-windows",
    L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", NULL, 0);
  AddFileEntry("linux", "Linux diagnostic (RAM only)", "@bootitem-linux",
    L"\\EFI\\LaurelLinux\\legacy-initrd\\linux.efi", LinuxOptions, sizeof(LinuxOptions));
  // Do not advertise Android/recovery while boot_b holds this test firmware.
  // No slot metadata writes or boot-image chainloading are implemented here.
  confd_set_boolean("boot.configs.recovery.show", false);
  confd_set_boolean("boot.configs.edl.show", false);
  confd_set_boolean("boot.configs.continue.show", false);
  confd_set_boolean("boot.configs.uefi-bootmenu.show", false);
  confd_set_string("boot.configs.bootloader.desc", "Fastboot (reset support unverified)");
  confd_set_string("boot.configs.poweroff.desc", "Power off (reset support unverified)");
}
