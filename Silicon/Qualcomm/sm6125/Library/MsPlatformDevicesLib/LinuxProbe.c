// SPDX-License-Identifier: BSD-2-Clause-Patent
// Optional direct EFI-stub launch from a dedicated directory on the existing
// ESP. Linux uses an initramfs and never mounts or changes phone partitions.
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Guid/FileInfo.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

#if LAUREL_LINUX_BOOT
STATIC EFI_EVENT mLinuxExitEvent;
#define LINUX_PROBE_DIR L"\\EFI\\LaurelLinux\\legacy-initrd"
STATIC CHAR16 mKernelPath[] = LINUX_PROBE_DIR L"\\linux.efi";
STATIC CHAR16 mOptions[] =
  L"acpi=force maxcpus=1 nokaslr efi=debug,noruntime "
  L"earlycon=efifb keep_bootcon console=tty0 loglevel=8 ignore_loglevel "
  L"clk_ignore_unused pd_ignore_unused panic=0 rdinit=/init arm_smccc.force_legacy "
  L"initrd=" LINUX_PROBE_DIR L"\\initrd.cpio.gz";

STATIC VOID EFIAPI LinuxExitNotification(EFI_EVENT Event, VOID *Context) {
  (VOID)Event; (VOID)Context;
  DEBUG((DEBUG_ERROR, "[LAUREL] LINUX ExitBootServices notification\n"));
}

STATIC EFI_STATUS ReadLinuxImage(EFI_FILE_PROTOCOL *File,
    EFI_PHYSICAL_ADDRESS *Buffer, UINTN *ImageSize) {
  EFI_FILE_INFO *Info;
  EFI_STATUS Status;
  UINTN InfoSize = 0, Offset = 0, ReadSize;
  UINT32 Crc = 0;
  *Buffer = 0; *ImageSize = 0;
  Status = File->GetInfo(File, &gEfiFileInfoGuid, &InfoSize, NULL);
  if (Status != EFI_BUFFER_TOO_SMALL) return EFI_ERROR(Status) ? Status : EFI_DEVICE_ERROR;
  Info = AllocatePool(InfoSize);
  if (Info == NULL) return EFI_OUT_OF_RESOURCES;
  Status = File->GetInfo(File, &gEfiFileInfoGuid, &InfoSize, Info);
  if (!EFI_ERROR(Status)) {
    if (Info->FileSize == 0 || Info->FileSize > SIZE_64MB) Status = EFI_BAD_BUFFER_SIZE;
    else *ImageSize = (UINTN)Info->FileSize;
  }
  FreePool(Info);
  if (EFI_ERROR(Status)) return Status;
  // A bounded buffer below 4 GiB isolates inherited DMA address limits from
  // EFI image relocation. The existing DMA protocol still does cache handling.
  *Buffer = MAX_UINT32;
  Status = gBS->AllocatePages(AllocateMaxAddress, EfiLoaderData,
    EFI_SIZE_TO_PAGES(*ImageSize), Buffer);
  DEBUG((DEBUG_ERROR, "[LAUREL] Linux read buffer=%lx size=%u: %r\n", *Buffer, *ImageSize, Status));
  if (EFI_ERROR(Status)) { *Buffer = 0; return Status; }
  while (Offset < *ImageSize) {
    ReadSize = MIN(SIZE_64KB, *ImageSize - Offset);
    Status = File->Read(File, &ReadSize, (VOID *)(UINTN)(*Buffer + Offset));
    if (EFI_ERROR(Status) || ReadSize == 0) {
      if (!EFI_ERROR(Status)) Status = EFI_END_OF_FILE;
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux read failed offset=%u: %r\n", Offset, Status));
      gBS->FreePages(*Buffer, EFI_SIZE_TO_PAGES(*ImageSize));
      *Buffer = 0;
      return Status;
    }
    Offset += ReadSize;
    if (Offset % SIZE_4MB == 0 || Offset == *ImageSize)
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux read %u / %u bytes\n", Offset, *ImageSize));
  }
  Status = gBS->CalculateCrc32((VOID *)(UINTN)*Buffer, *ImageSize, &Crc);
  DEBUG((DEBUG_ERROR, "[LAUREL] Linux file CRC32=%08x: %r\n", Crc, Status));
  if (EFI_ERROR(Status)) {
    gBS->FreePages(*Buffer, EFI_SIZE_TO_PAGES(*ImageSize));
    *Buffer = 0;
  }
  return Status;
}

VOID BootLinuxProbe(VOID) {
  EFI_STATUS Status;
  EFI_HANDLE *Handles = NULL, Image;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root, *File;
  EFI_LOADED_IMAGE_PROTOCOL *Loaded;
  EFI_DEVICE_PATH_PROTOCOL *Path;
  EFI_PHYSICAL_ADDRESS Buffer;
  UINTN ImageSize;
  UINTN Count = 0, I;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid,
    NULL, &Count, &Handles);
  DEBUG((DEBUG_ERROR, "[LAUREL] Linux probe: %u EFI filesystems, %r\n", Count, Status));
  if (!EFI_ERROR(Status)) {
    for (I = 0; I < Count; I++) {
      DEBUG((DEBUG_ERROR, "[LAUREL] FS[%u] HandleProtocol\n", I));
      Status = gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs);
      DEBUG((DEBUG_ERROR, "[LAUREL] FS[%u] protocol: %r\n", I, Status));
      if (EFI_ERROR(Status)) continue;
      Status = Fs->OpenVolume(Fs, &Root);
      DEBUG((DEBUG_ERROR, "[LAUREL] FS[%u] OpenVolume: %r\n", I, Status));
      if (EFI_ERROR(Status)) continue;
      Status = Root->Open(Root, &File, mKernelPath, EFI_FILE_MODE_READ, 0);
      DEBUG((DEBUG_ERROR, "[LAUREL] FS[%u] Open Linux: %r\n", I, Status));
      if (!EFI_ERROR(Status)) {
        Status = ReadLinuxImage(File, &Buffer, &ImageSize);
        File->Close(File);
      }
      Root->Close(Root);
      if (EFI_ERROR(Status)) continue;
      Path = FileDevicePath(Handles[I], mKernelPath);
      if (Path == NULL) {
        gBS->FreePages(Buffer, EFI_SIZE_TO_PAGES(ImageSize));
        Status = EFI_OUT_OF_RESOURCES; break;
      }
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux buffered LoadImage entering\n"));
      Status = gBS->LoadImage(FALSE, gImageHandle, Path, (VOID *)(UINTN)Buffer, ImageSize, &Image);
      gBS->FreePages(Buffer, EFI_SIZE_TO_PAGES(ImageSize));
      FreePool(Path);
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux EFI LoadImage: %r\n", Status));
      if (EFI_ERROR(Status)) break;
      Status = gBS->HandleProtocol(Image, &gEfiLoadedImageProtocolGuid, (VOID **)&Loaded);
      if (EFI_ERROR(Status)) { gBS->UnloadImage(Image); break; }
      Loaded->LoadOptions = mOptions;
      Loaded->LoadOptionsSize = sizeof(mOptions);
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux EFI base=%p size=%lu\n", Loaded->ImageBase, Loaded->ImageSize));
      DEBUG((DEBUG_ERROR, "[LAUREL] ACPI probe, one CPU, initramfs only\n"));
      Status = gBS->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY,
        LinuxExitNotification, NULL, &gEfiEventExitBootServicesGuid, &mLinuxExitEvent);
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux exit observer: %r\n", Status));
      gBS->SetWatchdogTimer(0, 0, 0, NULL);
      gBS->Stall(5000000);
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux EFI StartImage\n"));
      Status = gBS->StartImage(Image, NULL, NULL);
      DEBUG((DEBUG_ERROR, "[LAUREL] Linux returned: %r\n", Status));
      gBS->UnloadImage(Image);
      break;
    }
    FreePool(Handles);
  }
  DEBUG((DEBUG_ERROR, "[LAUREL] Linux probe stopped: %r. Return with Power + Volume Down.\n", Status));
  CpuDeadLoop();
}
#endif
