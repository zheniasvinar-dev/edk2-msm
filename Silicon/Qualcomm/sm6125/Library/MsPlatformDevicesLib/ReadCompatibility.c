// SPDX-License-Identifier: BSD-2-Clause-Patent
// Diagnostic read compatibility for the inherited Mi A3 UFS state. Reuse the
// standard Block I/O stack while bounding each request and its DMA host buffer.
#include <Uefi.h>
#include <Protocol/BlockIo.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>

#if LAUREL_BOOT_DIAGNOSTIC || LAUREL_GUI_BOOT
typedef struct {
  EFI_BLOCK_IO_PROTOCOL *Io;
  EFI_BLOCK_READ Read;
  EFI_PHYSICAL_ADDRESS Buffer;
  BOOLEAN Busy;
} COMPAT_READER;
STATIC COMPAT_READER *mReaders;
STATIC UINTN mReaderCount;

STATIC EFI_STATUS EFIAPI CompatRead(EFI_BLOCK_IO_PROTOCOL *This,
    UINT32 MediaId, EFI_LBA Lba, UINTN Size, VOID *Buffer) {
  UINTN I, Chunk, Offset = 0;
  UINT32 BlockSize;
  EFI_STATUS Status = EFI_NOT_FOUND;
  COMPAT_READER *Reader = NULL;
  for (I = 0; I < mReaderCount; I++) {
    if (mReaders[I].Io == This) { Reader = &mReaders[I]; break; }
  }
  if (Reader == NULL) return EFI_DEVICE_ERROR;
  BlockSize = This->Media->BlockSize;
  // Preserve original validation/media-change status for malformed requests.
  if (Size == 0 || Buffer == NULL || BlockSize == 0 || Size % BlockSize != 0 ||
      MediaId != This->Media->MediaId || !This->Media->MediaPresent ||
      (This->Media->IoAlign > 1 && (UINTN)Buffer % This->Media->IoAlign != 0))
    return Reader->Read(This, MediaId, Lba, Size, Buffer);
  if (Lba > This->Media->LastBlock || Size / BlockSize - 1 > This->Media->LastBlock - Lba)
    return Reader->Read(This, MediaId, Lba, Size, Buffer);
  if (Reader->Busy) return EFI_NOT_READY;
  Reader->Busy = TRUE;
  while (Offset < Size) {
    Chunk = MIN(SIZE_64KB, Size - Offset);
    Chunk -= Chunk % BlockSize;
    Status = Reader->Read(This, MediaId, Lba, Chunk, (VOID *)(UINTN)Reader->Buffer);
    if (EFI_ERROR(Status)) break;
    CopyMem((UINT8 *)Buffer + Offset, (VOID *)(UINTN)Reader->Buffer, Chunk);
    Offset += Chunk;
    Lba += Chunk / BlockSize;
  }
  Reader->Busy = FALSE;
  return Status;
}

VOID InstallReadCompatibility(VOID) {
  EFI_HANDLE *Handles = NULL;
  EFI_BLOCK_IO_PROTOCOL *Io;
  EFI_STATUS Status;
  UINTN Count = 0, I;
  EFI_PHYSICAL_ADDRESS Address;
  if (mReaders != NULL) return;
  Status = gBS->LocateHandleBuffer(ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR(Status)) return;
  mReaders = AllocateZeroPool(Count * sizeof(*mReaders));
  if (mReaders != NULL) {
    for (I = 0; I < Count; I++) {
      Status = gBS->HandleProtocol(Handles[I], &gEfiBlockIoProtocolGuid, (VOID **)&Io);
      if (EFI_ERROR(Status) || Io->Media->LogicalPartition || Io->Media->BlockSize == 0 ||
          Io->Media->BlockSize > SIZE_64KB || SIZE_64KB % Io->Media->BlockSize != 0 ||
          Io->Media->IoAlign > EFI_PAGE_SIZE) continue;
      Address = MAX_UINT32;
      Status = gBS->AllocatePages(AllocateMaxAddress, EfiBootServicesData,
        EFI_SIZE_TO_PAGES(SIZE_64KB), &Address);
      if (EFI_ERROR(Status)) continue;
      mReaders[mReaderCount].Io = Io;
      mReaders[mReaderCount].Read = Io->ReadBlocks;
      mReaders[mReaderCount].Buffer = Address;
      mReaderCount++;
      Io->ReadBlocks = CompatRead;
    }
  }
  FreePool(Handles);
  DEBUG((DEBUG_ERROR, "[LAUREL] Read compatibility: %u physical LUNs, 64 KiB requests, buffers below 4 GiB\n", mReaderCount));
}
#endif
