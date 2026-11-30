/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * CLP890 register protocol from the SOPHGO TrngLib implementation.
 * Copyright (c) 2015 Elliptic Technologies Inc.
 * Copyright (c) 2024 SOPHGO Inc.
 */
#include <PiDxe.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/IoLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/Rng.h>

#define CLP_BASE      0x7040020000ULL
#define CONTROL       0x00
#define MODE          0x04
#define SECURE_MODE   0x08
#define STATUS        0x0c
#define IRQ_STATUS    0x14
#define ALARM         0x18
#define RANDOM_DATA   0x24
#define BUSY          BIT31
#define DONE          BIT4
#define ALARM_PENDING BIT3
#define ZEROIZED      BIT0
#define GEN_NOISE     1
#define CREATE_STATE  3
#define GEN_RANDOM    6
#define ZEROIZE       15

STATIC CONST EFI_GUID mAlgorithm = {
  0x3b1b4d1f, 0x86d5, 0x41b2, { 0xbf, 0x70, 0x2e, 0x45, 0xb8, 0x96, 0x44, 0x49 }
};

STATIC EFI_STATUS
Command (UINT32 Op)
{
  UINT32 Completion = Op == ZEROIZE ? ZEROIZED : DONE;
  if ((MmioRead32 (CLP_BASE + STATUS) & BUSY) || MmioRead32 (CLP_BASE + ALARM)) {
    return EFI_DEVICE_ERROR;
  }
  MmioWrite32 (CLP_BASE + IRQ_STATUS, Completion);
  MmioWrite32 (CLP_BASE + CONTROL, Op);
  for (UINTN Elapsed = 0; Elapsed < 100000; Elapsed += 10) {
    UINT32 Flags = MmioRead32 (CLP_BASE + IRQ_STATUS);
    if (Flags & ALARM_PENDING) { return EFI_DEVICE_ERROR; }
    if ((Flags & Completion) && !(MmioRead32 (CLP_BASE + STATUS) & BUSY)) {
      MmioWrite32 (CLP_BASE + IRQ_STATUS, Completion);
      return EFI_SUCCESS;
    }
    MicroSecondDelay (10);
  }
  return EFI_TIMEOUT;
}

STATIC EFI_STATUS EFIAPI
Info (EFI_RNG_PROTOCOL *This, UINTN *Size, EFI_RNG_ALGORITHM *List)
{
  if (!This || !Size) { return EFI_INVALID_PARAMETER; }
  UINTN Capacity = *Size;
  *Size = sizeof (mAlgorithm);
  if (Capacity < *Size) { return EFI_BUFFER_TOO_SMALL; }
  if (!List) { return EFI_INVALID_PARAMETER; }
  CopyGuid (List, &mAlgorithm);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
GetRng (EFI_RNG_PROTOCOL *This, EFI_RNG_ALGORITHM *Algorithm, UINTN Bytes, UINT8 *Out)
{
  if (!This || !Out || Bytes == 0) { return EFI_INVALID_PARAMETER; }
  if (Algorithm && !CompareGuid (Algorithm, &mAlgorithm)) { return EFI_UNSUPPORTED; }
  EFI_TPL Old = gBS->RaiseTPL (TPL_NOTIFY);
  EFI_STATUS Status = EFI_SUCCESS;
  UINTN Done = 0;
  while (Done < Bytes && !EFI_ERROR (Status)) {
    Status = Command (ZEROIZE);
    if (!EFI_ERROR (Status)) { Status = Command (GEN_NOISE); }
    if (!EFI_ERROR (Status)) { Status = Command (CREATE_STATE); }
    for (UINTN I = 0; I < 128 && Done < Bytes && !EFI_ERROR (Status); I++) {
      Status = Command (GEN_RANDOM);
      if (EFI_ERROR (Status)) { break; }
      UINT32 Block[4];
      for (UINTN J = 0; J < ARRAY_SIZE (Block); J++) {
        Block[J] = MmioRead32 (CLP_BASE + RANDOM_DATA + J * sizeof (UINT32));
      }
      UINTN Count = MIN (Bytes - Done, sizeof (Block));
      CopyMem (Out + Done, Block, Count);
      Done += Count;
    }
  }
  if (!EFI_ERROR (Status)) { Status = Command (ZEROIZE); }
  if (EFI_ERROR (Status)) { ZeroMem (Out, Done); }
  gBS->RestoreTPL (Old);
  return Status;
}

EFI_STATUS EFIAPI
Sg2044RngEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  STATIC EFI_RNG_PROTOCOL Protocol = { Info, GetRng };
  EFI_STATUS Status = FdtMapMmio (CLP_BASE, EFI_PAGE_SIZE);
  if (EFI_ERROR (Status)) { return Status; }
  MmioWrite32 (CLP_BASE + SECURE_MODE, (10U << 2) | BIT1);
  MmioWrite32 (CLP_BASE + MODE, 0);
  UINT8 Probe[16];
  Status = GetRng (&Protocol, NULL, sizeof (Probe), Probe);
  if (EFI_ERROR (Status)) { return Status; }
  return gBS->InstallProtocolInterface (&Image, &gEfiRngProtocolGuid, EFI_NATIVE_INTERFACE, &Protocol);
}
