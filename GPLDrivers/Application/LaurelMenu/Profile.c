// SPDX-License-Identifier: LGPL-3.0-or-later
// Board profile for the existing Renegade SimpleInit/LVGL menu.
#include <Library/UefiBootManagerLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Guid/FileInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BlockIo.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleTextIn.h>
#include <Protocol/UsbIo.h>
#include <Protocol/LaurelPmic.h>
#include "boot.h"
#include "confd.h"
#include "filesystem.h"

#if LAUREL_USB_ENABLE
extern EFI_STATUS LaurelUsbHostPrepare(VOID);
extern EFI_STATUS LaurelUsbHostCleanup(VOID);
extern EFI_STATUS LaurelUsbNativeStart(VOID);
extern EFI_STATUS LaurelUsbNativeReport(VOID);
STATIC boot_main *mOriginalUefiOption;
STATIC boot_main *mOriginalLinuxOption;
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
STATIC int RunLinuxOption(boot_config *Config) {
  EFI_STATUS Cleanup = LaurelUsbHostCleanup();
  if (EFI_ERROR(Cleanup)) {
    Print(L"[USB] Cleanup before Linux boot incomplete: %r\n", Cleanup);
    gBS->Stall(8000000);
    return -1;
  }
  return mOriginalLinuxOption(Config);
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

STATIC boot_main *mLaurelNextOption;

STATIC EFI_STATUS CopyEspFile(IN CHAR16 *SourcePath, IN CHAR16 *DestPath, IN BOOLEAN OnlyIfDestMissing) {
  EFI_HANDLE *Handles = NULL;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root = NULL, *Src = NULL, *Probe = NULL, *Dst = NULL;
  EFI_FILE_INFO *Info = NULL;
  UINT8 *Buffer = NULL;
  UINTN Count = 0, I, InfoSize = 0, ReadSize, Written, Offset, Chunk;
  UINT64 FileSize = 0;
  EFI_STATUS Status;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
                                   NULL, &Count, &Handles);
  if (EFI_ERROR(Status)) return Status;

  for (I = 0; I < Count; I++) {
    Status = gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
    if (EFI_ERROR(Status)) continue;
    if (EFI_ERROR(Fs->OpenVolume(Fs, &Root))) continue;

    Status = Root->Open(Root, &Probe, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", EFI_FILE_MODE_READ, 0);
    if (!EFI_ERROR(Status)) Probe->Close(Probe);
    if (EFI_ERROR(Status)) { Root->Close(Root); continue; }

    if (OnlyIfDestMissing) {
      Status = Root->Open(Root, &Probe, DestPath, EFI_FILE_MODE_READ, 0);
      if (!EFI_ERROR(Status)) {
        Probe->Close(Probe);
        Root->Close(Root);
        FreePool(Handles);
        return EFI_ALREADY_STARTED;
      }
    }

    Status = Root->Open(Root, &Src, SourcePath, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(Status)) {
      Root->Close(Root);
      FreePool(Handles);
      return EFI_NOT_FOUND;
    }

    InfoSize = 0;
    Status = Src->GetInfo(Src, &gEfiFileInfoGuid, &InfoSize, NULL);
    if (Status == EFI_BUFFER_TOO_SMALL && InfoSize > 0) {
      Info = AllocatePool(InfoSize);
      if (Info != NULL) Status = Src->GetInfo(Src, &gEfiFileInfoGuid, &InfoSize, Info);
      else Status = EFI_OUT_OF_RESOURCES;
    }
    if (EFI_ERROR(Status) || Info == NULL || Info->FileSize == 0 || Info->FileSize > (4U * 1024U * 1024U)) {
      if (Info != NULL) FreePool(Info);
      Src->Close(Src); Root->Close(Root); FreePool(Handles);
      return EFI_BAD_BUFFER_SIZE;
    }
    FileSize = Info->FileSize;
    FreePool(Info);
    Info = NULL;

    Buffer = AllocatePool((UINTN)FileSize);
    if (Buffer == NULL) {
      Src->Close(Src); Root->Close(Root); FreePool(Handles);
      return EFI_OUT_OF_RESOURCES;
    }

    Offset = 0;
    Status = EFI_SUCCESS;
    while (Offset < (UINTN)FileSize) {
      ReadSize = (UINTN)FileSize - Offset;
      Status = Src->Read(Src, &ReadSize, Buffer + Offset);
      if (EFI_ERROR(Status) || ReadSize == 0) {
        if (!EFI_ERROR(Status)) Status = EFI_END_OF_FILE;
        break;
      }
      Offset += ReadSize;
    }
    Src->Close(Src);
    if (EFI_ERROR(Status) || Offset != (UINTN)FileSize) {
      FreePool(Buffer); Root->Close(Root); FreePool(Handles);
      return EFI_ERROR(Status) ? Status : EFI_DEVICE_ERROR;
    }

    // Delete existing destination cleanly before recreating so no trailing bytes remain.
    Status = Root->Open(Root, &Dst, DestPath, EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0);
    if (!EFI_ERROR(Status)) {
      Dst->Delete(Dst);
      Dst = NULL;
    }

    Status = Root->Open(Root, &Dst, DestPath,
                        EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
    if (EFI_ERROR(Status)) {
      FreePool(Buffer); Root->Close(Root); FreePool(Handles);
      return Status;
    }

    Offset = 0;
    while (Offset < (UINTN)FileSize) {
      Chunk = (UINTN)FileSize - Offset;
      if (Chunk > 65536U) Chunk = 65536U;
      Written = Chunk;
      Status = Dst->Write(Dst, &Written, Buffer + Offset);
      if (EFI_ERROR(Status) || Written == 0) {
        if (!EFI_ERROR(Status)) Status = EFI_DEVICE_ERROR;
        break;
      }
      Offset += Written;
    }
    if (!EFI_ERROR(Status)) Status = Dst->Flush(Dst);
    Dst->Close(Dst);
    Root->Close(Root);
    FreePool(Buffer);
    FreePool(Handles);
    return Status;
  }

  FreePool(Handles);
  return EFI_NOT_FOUND;
}

STATIC VOID EnsureDualBcdProfiles(VOID) {
  // On ESP, v37 saved the full-Windows BCD as BCD.pre-v37-storage and made current BCD WinPE.
  // Seed BCD.winpe and BCD.windows once if missing so switching works right inside SimpleInit.
  CopyEspFile(L"\\EFI\\Microsoft\\Boot\\BCD", L"\\EFI\\Microsoft\\Boot\\BCD.winpe", TRUE);
  CopyEspFile(L"\\EFI\\Microsoft\\Boot\\BCD.pre-v37-storage", L"\\EFI\\Microsoft\\Boot\\BCD.windows", TRUE);
}

STATIC int RunLaurelOption(boot_config *Config) {
  EFI_STATUS Status;
  if (strcmp(Config->ident, "win10") == 0 || strcmp(Config->ident, "win10-usb") == 0) {
    EnsureDualBcdProfiles();
    Status = CopyEspFile(L"\\EFI\\Microsoft\\Boot\\BCD.windows", L"\\EFI\\Microsoft\\Boot\\BCD", FALSE);
    if (EFI_ERROR(Status))
      Status = CopyEspFile(L"\\EFI\\Microsoft\\Boot\\BCD.pre-v37-storage", L"\\EFI\\Microsoft\\Boot\\BCD", FALSE);
    Print(L"[LAUREL] Activated Windows 10 BCD: %r\n", Status);
  } else if (strcmp(Config->ident, "winpe") == 0 || strcmp(Config->ident, "winpe-usb") == 0) {
    EnsureDualBcdProfiles();
    Status = CopyEspFile(L"\\EFI\\Microsoft\\Boot\\BCD.winpe", L"\\EFI\\Microsoft\\Boot\\BCD", FALSE);
    Print(L"[LAUREL] Activated WinPE BCD: %r\n", Status);
  }
  return mLaurelNextOption(Config);
}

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

STATIC EFI_FILE_PROTOCOL *OpenEspRoot(VOID) {
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0, I;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs = NULL;
  EFI_FILE_PROTOCOL *Root = NULL, *Probe = NULL;
  if (EFI_ERROR(gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles)))
    return NULL;
  for (I = 0; I < Count; I++) {
    if (EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) continue;
    if (EFI_ERROR(Fs->OpenVolume(Fs, &Root))) continue;
    if (!EFI_ERROR(Root->Open(Root, &Probe, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", EFI_FILE_MODE_READ, 0))) {
      Probe->Close(Probe);
      FreePool(Handles);
      return Root;
    }
    Root->Close(Root);
  }
  FreePool(Handles);
  return NULL;
}

#define LAUREL_RESCUE_OFFSET 0x800000ULL
#define LAUREL_RESCUE_MAGIC  "LAURELRESCUE0001"

STATIC EFI_STATUS SeedUsbRescueFromBootPartition(VOID) {
  EFI_HANDLE *Handles = NULL;
  UINTN Count = 0, I, Pass;
  EFI_PARTITION_INFO_PROTOCOL *PartInfo = NULL;
  EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
  EFI_FILE_PROTOCOL *EspRoot = NULL, *Dir = NULL, *Out = NULL;
  UINT8 *HdrBuf = NULL, *Buf = NULL, *EspHdr = NULL;
  UINT32 BlkSize = 0, HeaderBytes = 0;
  UINT64 RescueSize = 0, Remaining, Offset;
  UINTN InfoSize = 0, ToWrite, Written, Pos, ReadLen, ProbeLen;
  EFI_FILE_INFO *Info = NULL;
  EFI_STATUS Status;

  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR(Status) || Count == 0) return EFI_NOT_FOUND;

  // Pass 0 prefers boot_b (active slot on enrolled Mi A3), Pass 1 falls back to boot_a.
  for (Pass = 0; Pass < 2 && BlkIo == NULL; Pass++) {
    CONST CHAR16 *Want = (Pass == 0) ? L"boot_b" : L"boot_a";
    for (I = 0; I < Count; I++) {
      Status = gBS->HandleProtocol(Handles[I], &gEfiPartitionInfoProtocolGuid, (VOID **)&PartInfo);
      if (EFI_ERROR(Status) || PartInfo == NULL || PartInfo->Type != PARTITION_TYPE_GPT) continue;
      if (StrCmp(PartInfo->Info.Gpt.PartitionName, Want) != 0) continue;
      Status = gBS->HandleProtocol(Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&BlkIo);
      if (EFI_ERROR(Status) || BlkIo == NULL || BlkIo->Media == NULL || BlkIo->Media->BlockSize == 0) {
        BlkIo = NULL;
        continue;
      }
      BlkSize = BlkIo->Media->BlockSize;
      HeaderBytes = (BlkSize < 4096U) ? 4096U : BlkSize;
      if (BlkSize > 65536U || (LAUREL_RESCUE_OFFSET % BlkSize) != 0) {
        BlkIo = NULL;
        continue;
      }
      HdrBuf = AllocateZeroPool(HeaderBytes);
      if (HdrBuf == NULL) { BlkIo = NULL; break; }
      Status = BlkIo->ReadBlocks(BlkIo, BlkIo->Media->MediaId, LAUREL_RESCUE_OFFSET / BlkSize,
                                 HeaderBytes, HdrBuf);
      if (!EFI_ERROR(Status) && CompareMem(HdrBuf, LAUREL_RESCUE_MAGIC, 16) == 0) {
        CopyMem(&RescueSize, HdrBuf + 16, sizeof(UINT64));
        if (RescueSize >= 4096ULL && RescueSize <= 48ULL * 1024ULL * 1024ULL) break;
      }
      FreePool(HdrBuf);
      HdrBuf = NULL;
      BlkIo = NULL;
    }
  }
  FreePool(Handles);
  if (BlkIo == NULL || RescueSize == 0 || HdrBuf == NULL) {
    if (HdrBuf != NULL) FreePool(HdrBuf);
    return EFI_NOT_FOUND;
  }

  // Read first page of rescue.img from boot_b (contains Android boot header + SHA-1 digest at offset 576)
  // so we detect content updates even when 4 KiB-padded RescueSize is unchanged.
  Status = BlkIo->ReadBlocks(BlkIo, BlkIo->Media->MediaId,
                             (LAUREL_RESCUE_OFFSET + HeaderBytes) / BlkSize,
                             HeaderBytes, HdrBuf);
  if (EFI_ERROR(Status)) {
    FreePool(HdrBuf);
    return Status;
  }

  EspRoot = OpenEspRoot();
  if (EspRoot == NULL) {
    FreePool(HdrBuf);
    return EFI_NOT_FOUND;
  }

  Status = EspRoot->Open(EspRoot, &Out, L"\\EFI\\LaurelRescue\\rescue.img", EFI_FILE_MODE_READ, 0);
  if (!EFI_ERROR(Status) && Out != NULL) {
    Out->GetInfo(Out, &gEfiFileInfoGuid, &InfoSize, NULL);
    if (InfoSize > 0 && (Info = AllocateZeroPool(InfoSize)) != NULL) {
      if (!EFI_ERROR(Out->GetInfo(Out, &gEfiFileInfoGuid, &InfoSize, Info)) &&
          Info->FileSize == RescueSize) {
        EspHdr = AllocateZeroPool(HeaderBytes);
        ProbeLen = HeaderBytes;
        if (EspHdr != NULL &&
            !EFI_ERROR(Out->Read(Out, &ProbeLen, EspHdr)) &&
            ProbeLen == HeaderBytes &&
            CompareMem(EspHdr, HdrBuf, HeaderBytes) == 0) {
          FreePool(EspHdr);
          FreePool(Info);
          FreePool(HdrBuf);
          Out->Close(Out);
          EspRoot->Close(EspRoot);
          return EFI_SUCCESS;
        }
        if (EspHdr != NULL) FreePool(EspHdr);
      }
      FreePool(Info);
    }
    Out->Close(Out);
    Out = NULL;
  }
  FreePool(HdrBuf);
  HdrBuf = NULL;

  // Ensure \EFI\LaurelRescue directory exists
  if (!EFI_ERROR(EspRoot->Open(EspRoot, &Dir, L"\\EFI\\LaurelRescue",
      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, EFI_FILE_DIRECTORY)) && Dir != NULL) {
    Dir->Close(Dir);
  }

  // Delete stale rescue.img if present
  if (!EFI_ERROR(EspRoot->Open(EspRoot, &Out, L"\\EFI\\LaurelRescue\\rescue.img",
      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0)) && Out != NULL) {
    Out->Delete(Out);
    Out = NULL;
  }

  Status = EspRoot->Open(EspRoot, &Out, L"\\EFI\\LaurelRescue\\rescue.img",
      EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
  if (EFI_ERROR(Status) || Out == NULL) {
    EspRoot->Close(EspRoot);
    return EFI_ERROR(Status) ? Status : EFI_DEVICE_ERROR;
  }

  Buf = AllocatePool(1024 * 1024);
  if (Buf == NULL) {
    Out->Delete(Out);
    EspRoot->Close(EspRoot);
    return EFI_OUT_OF_RESOURCES;
  }

  Offset = LAUREL_RESCUE_OFFSET + HeaderBytes;
  Remaining = RescueSize;
  Status = EFI_SUCCESS;
  while (Remaining > 0) {
    ToWrite = (Remaining > (1024U * 1024U)) ? (1024U * 1024U) : (UINTN)Remaining;
    ReadLen = ((ToWrite + BlkSize - 1U) / BlkSize) * BlkSize;
    Status = BlkIo->ReadBlocks(BlkIo, BlkIo->Media->MediaId, Offset / BlkSize, ReadLen, Buf);
    if (EFI_ERROR(Status)) break;
    Pos = 0;
    while (Pos < ToWrite) {
      Written = ToWrite - Pos;
      Status = Out->Write(Out, &Written, Buf + Pos);
      if (EFI_ERROR(Status) || Written == 0) {
        if (!EFI_ERROR(Status)) Status = EFI_DEVICE_ERROR;
        break;
      }
      Pos += Written;
    }
    if (EFI_ERROR(Status)) break;
    Offset += ReadLen;
    Remaining -= ToWrite;
  }
  FreePool(Buf);
  if (EFI_ERROR(Status)) {
    Out->Delete(Out);
    EspRoot->Close(EspRoot);
    return Status;
  }
  Status = Out->Flush(Out);
  if (EFI_ERROR(Status)) {
    Out->Delete(Out);
    EspRoot->Close(EspRoot);
    return Status;
  }
  Out->Close(Out);
  EspRoot->Close(EspRoot);
  return EFI_SUCCESS;
}

STATIC VOID AddUsbRescueEntry(VOID) {
  fsvol_info **vols, *v;
  fsh *root = NULL, *img = NULL;
  char *imgu = NULL;
  SeedUsbRescueFromBootPartition();
  if (!(vols = fsvol_get_volumes())) return;
  for (size_t i = 0; (v = vols[i]); i++) {
    if (!fs_has_vol_feature(v->features, FSVOL_FILES)) continue;
    if (fsvol_open_volume(v, &root) != 0) continue;
    if (fs_open(root, &img, "EFI/LaurelRescue/rescue.img", FILE_FLAG_READ) == 0 &&
        fs_get_path_alloc(img, &imgu) == 0) {
      AddEntry("usb-rescue", "USB Rescue (PC Shell / Partitions)", BOOT_LINUX, "@bootitem-linux");
      confd_set_string("boot.configs.usb-rescue.extra.abootimg", imgu);
      confd_set_string("boot.configs.usb-rescue.extra.cmdline",
        "acpi=off efi=noruntime nokaslr earlycon=efifb keep_bootcon console=tty0 consoleblank=0 loglevel=8 clk_ignore_unused pd_ignore_unused regulator_ignore_unused");
      confd_set_boolean("boot.configs.usb-rescue.extra.use_uefi", true);
      confd_set_boolean("boot.configs.usb-rescue.extra.skip_dtbo", true);
      confd_set_boolean("boot.configs.usb-rescue.extra.skip_abootimg_cmdline", true);
      confd_set_boolean("boot.configs.usb-rescue.extra.skip_kernel_fdt_cmdline", true);
      confd_set_boolean("boot.configs.usb-rescue.extra.force_dtb_after_kernel", true);
      confd_set_boolean("boot.configs.usb-rescue.extra.add_simplefb", true);
      confd_set_boolean("boot.configs.usb-rescue.extra.update_splash", true);
      free(imgu);
      fs_close(&img);
      fs_close(&root);
      break;
    }
    if (img) { fs_close(&img); img = NULL; }
    fs_close(&root);
    root = NULL;
  }
  free(vols);
}

STATIC VOID AddArchLinuxEntry(VOID) {
  fsvol_info **vols, *v;
  fsh *root = NULL, *img = NULL;
  char *imgu = NULL;
  if (!(vols = fsvol_get_volumes())) return;
  for (size_t i = 0; (v = vols[i]); i++) {
    if (!fs_has_vol_feature(v->features, FSVOL_FILES)) continue;
    if (fsvol_open_volume(v, &root) != 0) continue;
    if (fs_open(root, &img, "EFI/ArchLinux/arch-boot.img", FILE_FLAG_READ) == 0 &&
        fs_get_path_alloc(img, &imgu) == 0) {
      AddEntry("arch-arm", "Arch Linux ARM (Mi A3)", BOOT_LINUX, "@bootitem-linux");
      confd_set_string("boot.configs.arch-arm.extra.abootimg", imgu);
      confd_set_string("boot.configs.arch-arm.extra.cmdline",
        "acpi=off efi=noruntime nokaslr earlycon=efifb keep_bootcon console=tty0 consoleblank=0 loglevel=6 clk_ignore_unused pd_ignore_unused regulator_ignore_unused");
      confd_set_boolean("boot.configs.arch-arm.extra.use_uefi", true);
      confd_set_boolean("boot.configs.arch-arm.extra.skip_dtbo", true);
      confd_set_boolean("boot.configs.arch-arm.extra.skip_abootimg_cmdline", true);
      confd_set_boolean("boot.configs.arch-arm.extra.skip_kernel_fdt_cmdline", true);
      confd_set_boolean("boot.configs.arch-arm.extra.force_dtb_after_kernel", true);
      confd_set_boolean("boot.configs.arch-arm.extra.add_simplefb", true);
      confd_set_boolean("boot.configs.arch-arm.extra.update_splash", true);
      free(imgu);
      imgu = NULL;
      fs_close(&img);
      img = NULL;
      if (fs_open(root, &img, "EFI/ArchLinux/arch-usb-host.img", FILE_FLAG_READ) == 0 &&
          fs_get_path_alloc(img, &imgu) == 0) {
        AddEntry("arch-usb", "Arch Linux ARM (USB Host + Wi-Fi)", BOOT_LINUX, "@bootitem-linux");
        confd_set_string("boot.configs.arch-usb.extra.abootimg", imgu);
        confd_set_string("boot.configs.arch-usb.extra.cmdline",
          "acpi=off efi=noruntime nokaslr earlycon=efifb keep_bootcon console=tty0 consoleblank=0 loglevel=6 clk_ignore_unused pd_ignore_unused regulator_ignore_unused mia3_usb_host=1");
        confd_set_boolean("boot.configs.arch-usb.extra.use_uefi", true);
        confd_set_boolean("boot.configs.arch-usb.extra.skip_dtbo", true);
        confd_set_boolean("boot.configs.arch-usb.extra.skip_abootimg_cmdline", true);
        confd_set_boolean("boot.configs.arch-usb.extra.skip_kernel_fdt_cmdline", true);
        confd_set_boolean("boot.configs.arch-usb.extra.force_dtb_after_kernel", true);
        confd_set_boolean("boot.configs.arch-usb.extra.add_simplefb", true);
        confd_set_boolean("boot.configs.arch-usb.extra.update_splash", true);
        free(imgu);
        imgu = NULL;
      }
      if (img) { fs_close(&img); img = NULL; }
      fs_close(&root);
      break;
    }
    if (img) { fs_close(&img); img = NULL; }
    fs_close(&root);
    root = NULL;
  }
  free(vols);
}

VOID LaurelMenuDefaults(VOID) {
#if LAUREL_USB_ENABLE
  LaurelUsbHostCleanup();
#endif
  confd_delete("boot.configs");
  confd_delete("boot.current");
  confd_delete("lua.on_post_startup");
  confd_set_boolean("boot.uefi_probe", false);
  confd_set_boolean("boot.uefi_bootmenu", true);
  confd_set_integer("boot.timeout", -1);
#if LAUREL_NATIVE_UFS_ENABLE
  confd_set_string("boot.default", "win10");
#elif LAUREL_USB_ENABLE
  confd_set_string("boot.default", "usb-menu");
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
  INT64 BootMgrOption;
  AsciiSPrint(ShellGuid, sizeof(ShellGuid), "%g", &gUefiShellFileGuid);
#if LAUREL_NATIVE_UFS_ENABLE
  AddFileEntry("win10", "Windows 10 Pro ARM64", "@bootitem-windows",
    L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", NULL, 0);
  if (confd_get_type("boot.configs.win10.extra.option") == TYPE_INTEGER) {
    BootMgrOption = confd_get_integer("boot.configs.win10.extra.option", 0x10000);
#if LAUREL_USB_ENABLE
    AddEntry("win10-usb", "Windows 10 Pro ARM64 + USB", BOOT_UEFI_OPTION, "@bootitem-windows");
    confd_set_integer("boot.configs.win10-usb.extra.option", BootMgrOption);
    confd_set_boolean("boot.configs.win10-usb.extra.laurel_usb_host", true);
#endif
    AddEntry("winpe", "Windows PE ARM64 (DiskPart / Recovery)", BOOT_UEFI_OPTION, "@bootitem-windows");
    confd_set_integer("boot.configs.winpe.extra.option", BootMgrOption);
#if LAUREL_USB_ENABLE
    AddEntry("winpe-usb", "Windows PE ARM64 + USB", BOOT_UEFI_OPTION, "@bootitem-windows");
    confd_set_integer("boot.configs.winpe-usb.extra.option", BootMgrOption);
    confd_set_boolean("boot.configs.winpe-usb.extra.laurel_usb_host", true);
#endif
  }
#else
  AddFileEntry("winpe", "Windows PE ARM64", "@bootitem-windows",
    L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", NULL, 0);
#if LAUREL_USB_ENABLE
  if (confd_get_type("boot.configs.winpe.extra.option") == TYPE_INTEGER) {
    AddEntry("winpe-usb", "Windows PE USB host test", BOOT_UEFI_OPTION, "@bootitem-windows");
    confd_set_integer("boot.configs.winpe-usb.extra.option",
      confd_get_integer("boot.configs.winpe.extra.option", 0x10000));
    confd_set_boolean("boot.configs.winpe-usb.extra.laurel_usb_host", true);
  }
#endif
#endif
  AddUsbRescueEntry();
  AddArchLinuxEntry();
  AddEntry("shell", "UEFI Shell", BOOT_EFI, "@bootitem-uefi-bootitem");
  confd_set_string("boot.configs.shell.extra.efi_fv_guid", ShellGuid);
  AddFileEntry("linux", "Linux diagnostic (RAM only)", "@bootitem-linux",
    L"\\EFI\\LaurelLinux\\legacy-initrd\\linux.efi", LinuxOptions, sizeof(LinuxOptions));
#if LAUREL_USB_ENABLE
  AddEntry("usb-menu", "Enable USB keyboard in menu", BOOT_UEFI_OPTION,
    "@bootitem-uefi-bootitem");
  confd_set_boolean("boot.configs.usb-menu.extra.laurel_menu_action", true);
  AddEntry("usb-diagnostics", "USB diagnostics (no Windows)", BOOT_UEFI_OPTION,
    "@bootitem-uefi-bootitem");
  confd_set_boolean("boot.configs.usb-diagnostics.extra.laurel_menu_action", true);
  if (boot_main_func[BOOT_UEFI_OPTION] != RunUsbOption &&
      boot_main_func[BOOT_UEFI_OPTION] != RunLaurelOption) {
    mOriginalUefiOption = boot_main_func[BOOT_UEFI_OPTION];
    boot_main_func[BOOT_UEFI_OPTION] = RunUsbOption;
  }
  if (boot_main_func[BOOT_LINUX] != RunLinuxOption) {
    mOriginalLinuxOption = boot_main_func[BOOT_LINUX];
    boot_main_func[BOOT_LINUX] = RunLinuxOption;
  }
#endif
  if (boot_main_func[BOOT_UEFI_OPTION] != RunLaurelOption) {
    mLaurelNextOption = boot_main_func[BOOT_UEFI_OPTION];
    boot_main_func[BOOT_UEFI_OPTION] = RunLaurelOption;
  }
  // Expose built-in SimpleInit tools, UEFI boot menu, recovery & EDL reboot options.
  confd_set_boolean("boot.configs.recovery.show", true);
  confd_set_boolean("boot.configs.edl.show", true);
  confd_set_boolean("boot.configs.continue.show", false);
  confd_set_boolean("boot.configs.uefi-bootmenu.show", true);
  confd_set_string("boot.configs.bootloader.desc", "Reboot to Fastboot");
  confd_set_string("boot.configs.poweroff.desc", "Power off");
}
