// SPDX-License-Identifier: BSD-2-Clause-Patent
// Read-only boot diagnostics. No partition writes or SoC clock changes.
#include <Uefi.h>
#include <Guid/Acpi.h>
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

STATIC VOID Report(CHAR16 *Name, BOOLEAN Pass) {
  DEBUG((DEBUG_ERROR, "[LAUREL] %s: %a\n", Name, Pass ? "PASS" : "UNAVAILABLE/FAIL"));
  Print(L"[LAUREL] %s: %s\r\n", Name, Pass ? L"PASS" : L"UNAVAILABLE/FAIL");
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
  if (!EFI_ERROR(Status)) Print(L"  %u descriptors; revision %u\r\n", Size / DescriptorSize, Version);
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
      Root->Close(Root);
    }
    FreePool(Handles);
  }
  Report(L"Read ARM64 Windows Boot Manager via EFI filesystem", Found);
}
VOID EFIAPI PlatformSetup(VOID) {
  EFI_STATUS Status; VOID *Protocol; UINTN I, Count = 0; EFI_HANDLE *Handles = NULL;
  EFI_TABLE_HEADER *Header; UINT32 Expected, Actual = 0; BOOLEAN Acpi = FALSE;
  DEBUG((DEBUG_ERROR, "[LAUREL] DXE/BDS READY\n"));
  Print(L"\r\nMi A3 Renegade hardware diagnostics\r\n");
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
  Print(L"Block I/O handles: %u (including logical partitions)\r\n", EFI_ERROR(Status) ? 0 : Count);
  if (!EFI_ERROR(Status)) FreePool(Handles);
  CheckWindowsFiles();
  Print(L"ExitBootServices and Windows execution require separate tests.\r\n");
  gBS->Stall(3000000);
}
