// SPDX-License-Identifier: BSD-2-Clause-Patent
// Reuse Renegade's screen logger and mirror to Mi A3's real ramoops console.
// Layout from attached recovery DT and downstream fs/pstore/ram{,_core}.c:
// 1 MiB at 0x61600000; dump 0xc0000; console 0x40000; RS(8,0x11d,0,1,4).
#define FBCON_USE_SHARED_POSITION 1
#define SerialPortInitialize ScreenSerialPortInitialize
#define SerialPortWrite ScreenSerialPortWrite
#include "../../../QcomPkg/Library/FrameBufferSerialPortLib/FrameBufferSerialPortLib.c"
#undef SerialPortInitialize
#undef SerialPortWrite

#define RAM_LOG_BASE 0x616C0000U
#define RAM_LOG_BYTES 0x40000U
#define ECC_BYTES 4U
#define ECC_BLOCK 128U
#define ECC_BLOCKS (((RAM_LOG_BYTES - 12 - ECC_BYTES) + 131) / 132)
#define LOG_CAPACITY (RAM_LOG_BYTES - 12 - (ECC_BLOCKS + 1) * ECC_BYTES)
#define LOG_SIGNATURE 0x43474244U

typedef struct { UINT32 Signature; UINT32 Start; UINT32 Size; UINT8 Data[LOG_CAPACITY]; } RAM_LOG;

// GF(256) arithmetic and systematic RS parity; no tables or dynamic allocation.
STATIC UINT8 GfMultiply(UINT8 A, UINT8 B) {
  UINT8 Result = 0;
  while (B != 0) {
    if (B & 1) Result ^= A;
    A = (UINT8)((A << 1) ^ ((A & 0x80) ? 0x1d : 0));
    B >>= 1;
  }
  return Result;
}
STATIC VOID EccEncode(volatile UINT8 *Data, UINTN Length, volatile UINT8 *Parity) {
  // (x+1)(x+2)(x+4)(x+8) = x^4 + 15*x^3 + 54*x^2 + 120*x + 64.
  UINT8 P[4] = {0,0,0,0};
  UINTN I; UINT8 F;
  for (I = 0; I < Length; I++) {
    F = Data[I] ^ P[0];
    P[0] = P[1] ^ GfMultiply(F, 15);
    P[1] = P[2] ^ GfMultiply(F, 54);
    P[2] = P[3] ^ GfMultiply(F, 120);
    P[3] = GfMultiply(F, 64);
  }
  for (I = 0; I < 4; I++) Parity[I] = P[I];
}
STATIC VOID AppendRamLog(UINT8 *Buffer, UINTN Length) {
  volatile RAM_LOG *Log = (volatile RAM_LOG *)(UINTN)RAM_LOG_BASE;
  volatile UINT8 *Parity = (volatile UINT8 *)&Log->Data[LOG_CAPACITY];
  UINTN Start, End, I, Block;
  if (Log->Signature != LOG_SIGNATURE || Log->Size > LOG_CAPACITY || Log->Start != Log->Size) {
    Log->Signature = LOG_SIGNATURE; Log->Start = 0; Log->Size = 0;
  }
  Start = Log->Size;
  if (Length > LOG_CAPACITY - Start) Length = LOG_CAPACITY - Start;
  if (Length == 0) return;
  for (I = 0; I < Length; I++) Log->Data[Start + I] = Buffer[I];
  End = Start + Length;
  for (Block = Start / ECC_BLOCK; Block <= (End - 1) / ECC_BLOCK; Block++) {
    UINTN Size = MIN(ECC_BLOCK, LOG_CAPACITY - Block * ECC_BLOCK);
    EccEncode(&Log->Data[Block * ECC_BLOCK], Size, &Parity[Block * ECC_BYTES]);
  }
  Log->Start = (UINT32)End; Log->Size = (UINT32)End;
  EccEncode((volatile UINT8 *)Log, 12, &Parity[ECC_BLOCKS * ECC_BYTES]);
  ArmDataSynchronizationBarrier();
  WriteBackDataCacheRange((VOID *)(UINTN)RAM_LOG_BASE, RAM_LOG_BYTES);
}
RETURN_STATUS EFIAPI SerialPortInitialize(VOID) {
  UINTN Interrupts = ArmGetInterruptState();
  FBCON_POSITION Saved;
  RETURN_STATUS Status;
  ArmDisableInterrupts();
  ConfigureFrameBuffer();
  Saved = m_Position;
  Status = ScreenSerialPortInitialize();
  if (Saved.x >= 0 && Saved.x < (INTN)(gWidth / (FONT_WIDTH + 1)) &&
      Saved.y >= 0 && Saved.y < (INTN)((gHeight - 1) / FONT_HEIGHT)) m_Position = Saved;
  if (Interrupts) ArmEnableInterrupts();
  return Status;
}
UINTN EFIAPI SerialPortWrite(UINT8 *Buffer, UINTN NumberOfBytes) {
  UINTN Interrupts = ArmGetInterruptState();
  ArmDisableInterrupts();
  if (!m_Initialized) SerialPortInitialize();
  AppendRamLog(Buffer, NumberOfBytes);
  ScreenSerialPortWrite(Buffer, NumberOfBytes);
  if (Interrupts) ArmEnableInterrupts();
  return NumberOfBytes;
}
