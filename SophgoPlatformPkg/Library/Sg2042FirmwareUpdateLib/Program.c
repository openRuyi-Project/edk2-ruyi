/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "Internal.h"

#define FMAP_OFFSET 0x20000U

BOOLEAN
EntryMatches (
  CONST UINT8 *Entry, CONST CHAR8 *Name, UINT32 Offset, UINT32 Size, UINT64 LoadAddress
  )
{
  return ReadUnaligned32 ((CONST VOID *)Entry) == SG2042_SCP_MAGIC &&
         !CompareMem (Entry + 4, Name, AsciiStrLen (Name) + 1) &&
         ReadUnaligned32 ((CONST VOID *)(Entry + 36)) == Offset &&
         ReadUnaligned32 ((CONST VOID *)(Entry + 40)) == Size &&
         ReadUnaligned64 ((CONST VOID *)(Entry + 48)) == LoadAddress;
}

EFI_STATUS
ValidateRomMap (CONST UINT8 *Rom)
{
  CONST UINT8 *Map = Rom + FMAP_OFFSET;
  if (CompareMem (Map, "__FMAP__\1\1", 10) || ReadUnaligned64 ((CONST VOID *)(Map + 10)) != 0 ||
      ReadUnaligned32 ((CONST VOID *)(Map + 18)) != SIZE_8MB || CompareMem (Map + 22, "FLASH", 6) ||
      ReadUnaligned16 ((CONST VOID *)(Map + 54)) != 3) {
    return EFI_COMPROMISED_DATA;
  }

  STATIC CONST struct { UINT32 Offset; UINT32 Size; CONST CHAR8 *Name; } Areas[] = {
    { 0, FMAP_OFFSET, "BOOTBLOCK" },
    { FMAP_OFFSET, CBFS_OFFSET - FMAP_OFFSET, "FMAP" },
    { CBFS_OFFSET, SIZE_8MB - CBFS_OFFSET, "COREBOOT" }
  };
  for (UINTN I = 0; I < ARRAY_SIZE (Areas); I++) {
    CONST UINT8 *Area = Map + 56 + 42 * I;
    if (ReadUnaligned32 ((CONST VOID *)Area) != Areas[I].Offset ||
        ReadUnaligned32 ((CONST VOID *)(Area + 4)) != Areas[I].Size ||
        CompareMem (Area + 8, Areas[I].Name, AsciiStrLen (Areas[I].Name) + 1)) {
      return EFI_COMPROMISED_DATA;
    }
  }

  return EFI_SUCCESS;
}

EFI_STATUS
ProgramRegions (SG2042_SPI_NOR *Nor, CONST UINT8 *Image, CONST SOPHGO_FLASH_REGION *Regions,
                UINTN Count, FIRMWARE_UPDATE_PROGRESS Progress, VOID *Context)
{
  EFI_FIRMWARE_VOLUME_BLOCK_PROTOCOL *Fvb = NULL;
  EFI_FVB_ATTRIBUTES_2 Attributes;
  EFI_STATUS Status;
  UINTN Total = 0, Done = 0;
  for (UINTN I = 0; I < Count; I++) { Total += Regions[I].Bytes; }
  UINT8 *Scratch = AllocatePool (2 * SIZE_4KB);
  if (!Scratch) { return EFI_OUT_OF_RESOURCES; }
  UINT8 *Expected = Scratch + SIZE_4KB;
  Status = FirmwareUpdateFreezeNv (&Fvb, &Attributes);
  if (EFI_ERROR (Status)) { FreePool (Scratch); return Status; }
  for (UINTN I = 0; I < Count && !EFI_ERROR (Status); I++) {
    for (UINT32 Pos = 0; Pos < Regions[I].Bytes; Pos += SIZE_4KB) {
      UINT32 Offset = Regions[I].Base + Pos;
      CONST UINT8 *Data = Image + Regions[I].ImageOffset + Pos;
      UINTN Bytes = MIN (SIZE_4KB, Regions[I].Bytes - Pos);
      Status = Progress ? Progress (FirmwareUpdateRead, Done, Total, Context) : EFI_SUCCESS;
      if (EFI_ERROR (Status)) { break; }
      EFI_TPL OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
      Status = Sg2042SpiRead (Nor, Offset, SIZE_4KB, Scratch);
      gBS->RestoreTPL (OldTpl);
      if (EFI_ERROR (Status)) { break; }
      if (CompareMem (Scratch, Data, Bytes) != 0) {
        CopyMem (Expected, Scratch, SIZE_4KB);
        CopyMem (Expected, Data, Bytes);
        Status = Progress ? Progress (FirmwareUpdateErase, Done, Total, Context) : EFI_SUCCESS;
        if (EFI_ERROR (Status)) { break; }
        OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
        Status = Sg2042SpiErase (Nor, Offset);
        gBS->RestoreTPL (OldTpl);
        if (EFI_ERROR (Status)) { break; }
        for (UINTN Page = 0; Page < SIZE_4KB; Page += 256) {
          UINTN Byte;
          for (Byte = 0; Byte < 256; Byte++) {
            if (Expected[Page + Byte] != 0xff) { break; }
          }
          if (Byte == 256) { continue; }
          OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
          Status = Sg2042SpiProgram (Nor, Offset + Page, 256, Expected + Page);
          gBS->RestoreTPL (OldTpl);
          if (EFI_ERROR (Status)) { break; }
        }
        if (EFI_ERROR (Status)) { break; }
        Status = Progress ? Progress (FirmwareUpdateVerify, Done, Total, Context) : EFI_SUCCESS;
        if (EFI_ERROR (Status)) { break; }
        OldTpl = gBS->RaiseTPL (TPL_NOTIFY);
        Status = Sg2042SpiRead (Nor, Offset, SIZE_4KB, Scratch);
        gBS->RestoreTPL (OldTpl);
        if (!EFI_ERROR (Status) && CompareMem (Expected, Scratch, SIZE_4KB)) { Status = EFI_CRC_ERROR; }
        if (EFI_ERROR (Status)) { break; }
      }
      Done += Bytes;
    }
  }
  if (!EFI_ERROR (Status) && Progress) { Status = Progress (FirmwareUpdateVerify, Total, Total, Context); }
  if (Fvb != NULL) {
    EFI_STATUS Restore = Fvb->SetAttributes (Fvb, &Attributes);
    if (!EFI_ERROR (Status)) { Status = Restore; }
  }
  FreePool (Scratch);
  return Status;
}
