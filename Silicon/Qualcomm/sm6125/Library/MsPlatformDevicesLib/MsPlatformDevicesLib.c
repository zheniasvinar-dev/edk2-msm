// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only boot diagnostics. No partition writes or SoC clock changes.
#include <Uefi.h>
#include <Guid/Acpi.h>
#include <Guid/EventGroup.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Protocol/BlockIo.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MsPlatformDevicesLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/FrameBufferLayoutLib.h>
#include <Library/SerialPortLib.h>

STATIC VOID Report(CHAR16 *Name, BOOLEAN Pass);
#if LAUREL_GUI_BOOT
VOID InstallReadCompatibility(VOID);
#endif
#if LAUREL_LINUX_BOOT
VOID BootLinuxProbe(VOID);
#endif

#if LAUREL_BOOT_DIAGNOSTIC
VOID InstallReadCompatibility(VOID);
STATIC EFI_EVENT mHandoffEvent;
#if LAUREL_BOOT_DIAGNOSTIC == 2
STATIC PLATFORM_FRAME_BUFFER mHandoffLayout;
#endif

STATIC VOID EFIAPI HandoffProbe(EFI_EVENT Event, VOID *Context) {
  (VOID)Event; (VOID)Context;
#if LAUREL_BOOT_DIAGNOSTIC == 1
  PLATFORM_FRAME_BUFFER Layout;
  // No allocations or Boot Services in the exit notification. This diagnostic
  // deliberately never returns, so it proves only that ExitBootServices was
  // requested, not that it completed or the Windows kernel executed.
  if (!RETURN_ERROR(GetPlatformFrameBuffer(&Layout))) {
    ZeroMem((VOID *)(UINTN)Layout.Address, (UINTN)Layout.Stride * Layout.Height);
    ZeroMem((VOID *)(UINTN)(Layout.Address + (UINT64)Layout.Stride * Layout.Height), 2 * sizeof(INTN));
  }
  SerialPortInitialize();
  DEBUG((DEBUG_ERROR, "[LAUREL] EXIT_BOOT_SERVICES REACHED\n"));
  DEBUG((DEBUG_ERROR, "[LAUREL] Intentional diagnostic stop. Kernel execution NOT confirmed.\n"));
  CpuDeadLoop();
#else
  // Continuing trace: use only the scanout captured before launching Windows.
  // No logging, allocation, MMIO discovery or delays at the handoff boundary.
  // A visible green strip confirms notification only, not kernel execution.
  UINTN X, Y;
  if (mHandoffLayout.BitsPerPixel == 32 && mHandoffLayout.Height >= 16 &&
      mHandoffLayout.Stride / 4 >= mHandoffLayout.Width) {
    for (Y = mHandoffLayout.Height - 16; Y < mHandoffLayout.Height; Y++) {
      volatile UINT32 *Row = (volatile UINT32 *)(UINTN)(mHandoffLayout.Address + (UINT64)Y * mHandoffLayout.Stride);
      for (X = 0; X < mHandoffLayout.Width; X++) Row[X] = 0x0000FF00;
    }
    MemoryFence();
  }
#endif
}

#if LAUREL_BOOT_DIAGNOSTIC == 1
STATIC VOID CheckWimRead(EFI_FILE_PROTOCOL *Root) {
  EFI_FILE_PROTOCOL *File;
  EFI_STATUS Status;
  EFI_PHYSICAL_ADDRESS Buffer = 0;
  UINTN Size;
  UINT64 Expected = 0, Total = 0;
  BOOLEAN Signature = FALSE;
  Status = Root->Open(Root, &File, L"\\sources\\boot.wim", EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR(Status)) return;
  Status = File->SetPosition(File, MAX_UINT64);
  if (!EFI_ERROR(Status)) Status = File->GetPosition(File, &Expected);
  if (!EFI_ERROR(Status)) Status = File->SetPosition(File, 0);
  Buffer = MAX_UINT32;
  if (!EFI_ERROR(Status)) Status = gBS->AllocatePages(AllocateMaxAddress, EfiBootServicesData,
      EFI_SIZE_TO_PAGES(SIZE_64KB), &Buffer);
  DEBUG((DEBUG_ERROR, "[LAUREL] WIM bytes=%lu buffer=%lx status=%r\n", Expected, Buffer, Status));
  if (!EFI_ERROR(Status)) {
    do {
      Size = SIZE_64KB;
      Status = File->Read(File, &Size, (VOID *)(UINTN)Buffer);
      if (EFI_ERROR(Status)) break;
      if (Total == 0 && Size >= 8) Signature = CompareMem((VOID *)(UINTN)Buffer, "MSWIM\0\0\0", 8) == 0;
      Total += Size;
      if (Size != 0 && (Total == SIZE_64KB || Total % SIZE_4MB == 0))
        DEBUG((DEBUG_ERROR, "[LAUREL] WIM read %lu / %lu bytes\n", Total, Expected));
    } while (Size != 0 && Total <= Expected);
    gBS->FreePages(Buffer, EFI_SIZE_TO_PAGES(SIZE_64KB));
  }
  DEBUG((DEBUG_ERROR, "[LAUREL] WIM read bytes=%lu status=%r\n", Total, Status));
  Report(L"Whole WIM read (no integrity hash)", !EFI_ERROR(Status) && Signature && Expected != 0 && Total == Expected);
  File->Close(File);
}
#endif
#endif

STATIC VOID Report(CHAR16 *Name, BOOLEAN Pass) {
  DEBUG((DEBUG_ERROR, "[LAUREL] %s: %a\n", Name, Pass ? "PASS" : "UNAVAILABLE/FAIL"));
}
STATIC VOID CheckMemoryMap(VOID) {
  EFI_STATUS Status; EFI_MEMORY_DESCRIPTOR *Map;
  UINTN Size = 0, Key, DescriptorSize = 0; UINT32 Version;
  Status = gBS->GetMemoryMap(&Size, NULL, &Key, &DescriptorSize, &Version);
  if (Status != EFI_BUFFER_TOO_SMALL || DescriptorSize == 0) { Report(L"GetMemoryMap", FALSE); return; }
  Size += 16 * DescriptorSize;
  Map = AllocatePool(Size);
  if (Map == NULL) { Report(L"GetMemoryMap", FALSE); return; }
  Status = gBS->GetMemoryMap(&Size, Map, &Key, &DescriptorSize, &Version);
  Report(L"GetMemoryMap", !EFI_ERROR(Status));
  if (!EFI_ERROR(Status)) {
    UINTN Offset; UINT64 FreeBytes = 0, Largest = 0;
    for (Offset = 0; Offset < Size; Offset += DescriptorSize) {
      EFI_MEMORY_DESCRIPTOR *Entry = (VOID *)((UINT8 *)Map + Offset);
      if (Entry->Type == EfiConventionalMemory) {
        UINT64 Bytes = EFI_PAGES_TO_SIZE(Entry->NumberOfPages);
        FreeBytes += Bytes;
        if (Bytes > Largest) Largest = Bytes;
      }
    }
    DEBUG((DEBUG_ERROR, "  %u descriptors; revision %u\n", Size / DescriptorSize, Version));
    DEBUG((DEBUG_ERROR, "[LAUREL] Free RAM=%lu MiB largest=%lu MiB\n", FreeBytes / SIZE_1MB, Largest / SIZE_1MB));
  }
  FreePool(Map);
}
STATIC VOID CheckVariables(VOID) {
  EFI_GUID Guid = {0xaba61250,0x05de,0x44cd,{0x90,0x76,0x61,0x25,0x00,0x00,0x00,0x01}};
  UINT32 Value = 0x6125, Read = 0; UINTN Size = sizeof(Read); EFI_STATUS Status;
  Status = gRT->SetVariable(L"LaurelVolatileTest", &Guid,
    EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS, sizeof(Value), &Value);
  if (!EFI_ERROR(Status)) Status = gRT->GetVariable(L"LaurelVolatileTest", &Guid, NULL, &Size, &Read);
  Report(L"Volatile variable roundtrip", !EFI_ERROR(Status) && Read == Value);
  if (!EFI_ERROR(Status)) gRT->SetVariable(L"LaurelVolatileTest", &Guid, 0, 0, NULL);
}
STATIC VOID CheckTimer(VOID) {
  EFI_EVENT Event; EFI_STATUS Status; UINTN Attempts;
  Status = gBS->CreateEvent(EVT_TIMER, TPL_CALLBACK, NULL, NULL, &Event);
  if (EFI_ERROR(Status)) { Report(L"Timer event", FALSE); return; }
  Status = gBS->SetTimer(Event, TimerRelative, 100000); // 10 ms in 100 ns units
  if (!EFI_ERROR(Status)) {
    for (Attempts = 0; Attempts < 100; Attempts++) {
      gBS->Stall(1000);
      Status = gBS->CheckEvent(Event);
      if (Status != EFI_NOT_READY) break;
    }
  }
  Report(L"Timer event", Status == EFI_SUCCESS);
  gBS->CloseEvent(Event);
}
#if !LAUREL_LINUX_BOOT
STATIC VOID CheckWindowsFiles(VOID) {
  EFI_HANDLE *Handles = NULL; UINTN Count = 0, I;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *Fs;
  EFI_FILE_PROTOCOL *Root, *File;
  UINT8 Header[4096]; UINTN Size; UINT32 PeOffset; EFI_STATUS Status;
  BOOLEAN Found = FALSE;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiSimpleFileSystemProtocolGuid, NULL, &Count, &Handles);
  if (!EFI_ERROR(Status)) {
    for (I = 0; I < Count; I++) {
      if (EFI_ERROR(gBS->HandleProtocol(Handles[I], &gEfiSimpleFileSystemProtocolGuid, (VOID **)&Fs))) continue;
      if (EFI_ERROR(Fs->OpenVolume(Fs, &Root))) continue;
      Status = Root->Open(Root, &File, L"\\EFI\\Microsoft\\Boot\\bootmgfw.efi", EFI_FILE_MODE_READ, 0);
      if (!EFI_ERROR(Status)) {
        Size = sizeof(Header); Status = File->Read(File, &Size, Header);
        if (!EFI_ERROR(Status) && Size >= 64 && Header[0] == 'M' && Header[1] == 'Z') {
          PeOffset = ReadUnaligned32((UINT32 *)&Header[0x3c]);
          if (PeOffset <= Size - 6 && ReadUnaligned32((UINT32 *)&Header[PeOffset]) == 0x4550 &&
              ReadUnaligned16((UINT16 *)&Header[PeOffset + 4]) == 0xAA64) Found = TRUE;
        }
        File->Close(File);
      }
#if LAUREL_BOOT_DIAGNOSTIC == 1
      CheckWimRead(Root);
#endif
      Root->Close(Root);
    }
    FreePool(Handles);
  }
  Report(L"Read ARM64 Windows Boot Manager via EFI filesystem", Found);
}
#endif
VOID EFIAPI PlatformSetup(VOID) {
  EFI_STATUS Status; VOID *Protocol; UINTN I, Count = 0; EFI_HANDLE *Handles = NULL;
  EFI_TABLE_HEADER *Header; UINT32 Expected, Actual = 0; BOOLEAN Acpi = FALSE;
#if LAUREL_LINUX_BOOT || LAUREL_BOOT_DIAGNOSTIC
  {
    PLATFORM_FRAME_BUFFER Layout;
    if (!RETURN_ERROR(GetPlatformFrameBuffer(&Layout))) {
      ZeroMem((VOID *)(UINTN)Layout.Address, (UINTN)Layout.Stride * Layout.Height);
      ZeroMem((VOID *)(UINTN)(Layout.Address + (UINT64)Layout.Stride * Layout.Height), 2 * sizeof(INTN));
      SerialPortInitialize();
    }
  }
#endif
  DEBUG((DEBUG_ERROR, "[LAUREL] DXE/BDS READY\n"));
  DEBUG((DEBUG_ERROR, "\nMi A3 Renegade hardware diagnostics\n"));
  Header = AllocateCopyPool(gST->Hdr.HeaderSize, gST);
  if (Header != NULL) {
    Expected = Header->CRC32; Header->CRC32 = 0;
    Status = gBS->CalculateCrc32(Header, Header->HeaderSize, &Actual);
    Report(L"EFI system table CRC32", !EFI_ERROR(Status) && Actual == Expected);
    FreePool(Header);
  }
  Status = gBS->HandleProtocol(gImageHandle, &gEfiLoadedImageProtocolGuid, &Protocol);
  Report(L"EFI Loaded Image protocol", !EFI_ERROR(Status));
  CheckMemoryMap(); CheckVariables(); CheckTimer();
  Status = gBS->LocateProtocol(&gEfiGraphicsOutputProtocolGuid, NULL, &Protocol);
  Report(L"GOP publication (visual confirmation required)", !EFI_ERROR(Status));
  for (I = 0; I < gST->NumberOfTableEntries; I++) {
    if (CompareGuid(&gST->ConfigurationTable[I].VendorGuid, &gEfiAcpi20TableGuid)) Acpi = TRUE;
  }
  Report(L"ACPI RSDP publication", Acpi);
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  DEBUG((DEBUG_ERROR, "Block I/O handles: %u (including logical partitions)\n", EFI_ERROR(Status) ? 0 : Count));
  if (!EFI_ERROR(Status)) FreePool(Handles);
#if LAUREL_BOOT_DIAGNOSTIC || LAUREL_GUI_BOOT
  InstallReadCompatibility();
#endif
#if LAUREL_LINUX_BOOT
  BootLinuxProbe();
#else
  CheckWindowsFiles();
#endif
#if LAUREL_BOOT_DIAGNOSTIC
#if LAUREL_BOOT_DIAGNOSTIC == 2
  Status = GetPlatformFrameBuffer(&mHandoffLayout);
  Report(L"Handoff scanout capture", !EFI_ERROR(Status));
#endif
  Status = gBS->CreateEventEx(EVT_NOTIFY_SIGNAL, TPL_NOTIFY, HandoffProbe, NULL,
    &gEfiEventExitBootServicesGuid, &mHandoffEvent);
#if LAUREL_BOOT_DIAGNOSTIC == 1
  Report(L"ExitBootServices stop probe armed", !EFI_ERROR(Status));
  DEBUG((DEBUG_ERROR, "[LAUREL] Diagnostic pause: 10 seconds before Windows boot.\n"));
  gBS->Stall(10000000);
#else
  Report(L"ExitBootServices continuing trace armed", !EFI_ERROR(Status));
  DEBUG((DEBUG_ERROR, "[LAUREL] Green strip = handoff notification; no intentional stop.\n"));
#endif
#endif
  DEBUG((DEBUG_ERROR, "ExitBootServices and Windows execution require separate tests.\n"));
  gBS->Stall(3000000);
}
