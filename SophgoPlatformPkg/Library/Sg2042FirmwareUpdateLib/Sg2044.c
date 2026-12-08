/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CorebootImageLib.h>
#include <Library/FdtBoardInfoLib.h>
#include <Library/FdtLib.h>
#include <Library/Sg2044BootFlashLib.h>
#include "Internal.h"

#define IMAGE_SIZE (SG2044_COREBOOT + SIZE_8MB)
// The bootblock padding immediately before the FMAP holds the pending table.
#define PENDING_TABLE (SG2044_COREBOOT + 0x20000 - SIZE_4KB)

STATIC BOOLEAN
IsErased (CONST UINT8 *Data, UINTN Bytes)
{
  for (UINTN I = 0; I < Bytes; I++) {
    if (Data[I] != 0xff) { return FALSE; }
  }
  return TRUE;
}

STATIC EFI_STATUS
CheckImage (CONST UINT8 *Image, UINTN Size, CONST VOID *Fdt)
{
  if (Image == NULL || Size != IMAGE_SIZE) { return EFI_BAD_BUFFER_SIZE; }
  if (!IsErased (Image + PENDING_TABLE, SIZE_4KB)) { return EFI_COMPROMISED_DATA; }
  CONST UINT8 *Table = Image + SG2044_TABLE;
  UINT32 FsblSize = ReadUnaligned32 ((CONST VOID *)(Table + 40));
  if (FsblSize < sizeof (UINT32) || FsblSize > SG2044_VARIABLES - SG2044_FSBL ||
      IsZeroBuffer (Image + SG2044_FSBL, sizeof (UINT32)) ||
      ReadUnaligned32 ((CONST VOID *)(Image + SG2044_FSBL)) == MAX_UINT32 ||
      !EntryMatches (Table, "fsbl.bin", SG2044_FSBL, FsblSize, 0x7010080000ULL) ||
      !EntryMatches (Table + SCP_ENTRY_SIZE, "ruyi-vars", SG2044_VARIABLES, SG2044_STORE_BYTES, 0) ||
      !EntryMatches (Table + 2 * SCP_ENTRY_SIZE, "zsbl.bin", SG2044_COREBOOT, SIZE_8MB, 0x90000000) ||
      ReadUnaligned32 ((CONST VOID *)(Table + 3 * SCP_ENTRY_SIZE)) != MAX_UINT32) {
    return EFI_COMPROMISED_DATA;
  }
  CONST UINT8 *Rom = Image + SG2044_COREBOOT;
  EFI_STATUS Status = ValidateRomMap (Rom);
  if (EFI_ERROR (Status)) { return Status; }
  // Both boards use the same coreboot configuration. Match the DTB
  // against the running board before allowing an update.
  BOOLEAN Srd312 = FdtStringListSearch (Fdt, 0, "compatible", "sophgo,srd3-12") >= 0;
  if (!Srd312 && FdtStringListSearch (Fdt, 0, "compatible", "sophgo,srd3-10") < 0) {
    return EFI_UNSUPPORTED;
  }
  CONST COREBOOT_IMAGE_LAYOUT Layout = {
    Srd312 ? "sophgo,srd3-12" : "sophgo,srd3-10", "CONFIG_BOARD_SOPHGO_SRD3_10=y", NULL, 0x80200000, SIZE_8MB
  };
  return CorebootImageValidateDtbWithPayload (
           Rom + CBFS_OFFSET, SIZE_8MB - CBFS_OFFSET, &Layout,
           Srd312 ? "sg2044-sophgo-srd3-12.dtb" : "sg2044-sophgo-srd3-10.dtb",
           "CONFIG_DRIVERS_EFI_VARIABLE_STORE=y", "fallback/opensbi-rva23"
           );
}

STATIC EFI_STATUS
CompareFlash (SG2042_SPI_NOR *Nor, UINT32 Start, CONST UINT8 *Expected, UINT32 Size)
{
  UINT8 Block[SIZE_1KB];
  while (Size > 0) {
    UINT32 Bytes = MIN (Size, sizeof (Block));
    EFI_STATUS Status = Sg2042SpiRead (Nor, Start, Bytes, Block);
    if (EFI_ERROR (Status)) { return Status; }
    if (CompareMem (Block, Expected, Bytes)) { return EFI_COMPROMISED_DATA; }
    Start += Bytes;
    Expected += Bytes;
    Size -= Bytes;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
CheckUpdate (SG2042_SPI_NOR *Nor, CONST UINT8 *Image, UINTN Size, BOOLEAN *TableChanged)
{
  CONST VOID *Fdt;
  RUYI_BOARD_INFO Info;
  UINT8 Table[SIZE_4KB];
  UINT32 Start;
  EFI_STATUS Status = FdtBoardInfoGet (&Info, &Fdt);
  if (EFI_ERROR (Status)) { return Status; }
  Status = CheckImage (Image, Size, Fdt);
  if (EFI_ERROR (Status)) { return Status; }
  Status = Sg2044OpenBootFlash (Fdt, Nor);
  if (!EFI_ERROR (Status)) { Status = Sg2042SpiRead (Nor, SG2044_TABLE, sizeof (Table), Table); }
  if (EFI_ERROR (Status)) { return Status; }

  CONST UINT8 *Expected = Image + SG2044_TABLE;
  *TableChanged = CompareMem (Table, Expected, sizeof (Table)) != 0;
  if (!*TableChanged || IsErased (Table, sizeof (Table))) { return EFI_SUCCESS; }
  Status = Sg2044FindVariableStore (Table, &Start);
  if (!EFI_ERROR (Status)) { return EFI_SUCCESS; }

  // Once both boot files are verified, the updater saves the target
  // table in the bootblock padding before erasing the live table.
  EFI_STATUS Pending = CompareFlash (Nor, PENDING_TABLE, Expected, SIZE_4KB);
  if (EFI_ERROR (Pending) && Pending != EFI_COMPROMISED_DATA) { return Pending; }
  if (Pending == EFI_COMPROMISED_DATA) {
    // Earlier updaters had no pending copy. Only accept an incomplete
    // program of this table, never a different usable variable store.
    if (Status == EFI_UNSUPPORTED) { return Status; }
    for (UINTN Index = 0; Index < sizeof (Table); Index++) {
      if ((Table[Index] & Expected[Index]) != Expected[Index]) { return Status; }
    }
  }
  UINT32 FsblSize = ReadUnaligned32 ((CONST VOID *)(Expected + 40));
  Status = CompareFlash (Nor, SG2044_FSBL, Image + SG2044_FSBL, FsblSize);
  if (!EFI_ERROR (Status)) {
    Status = CompareFlash (Nor, SG2044_COREBOOT, Image + SG2044_COREBOOT, PENDING_TABLE - SG2044_COREBOOT);
  }
  if (EFI_ERROR (Status)) { return Status; }
  UINT32 Tail = PENDING_TABLE + SIZE_4KB;
  return CompareFlash (Nor, Tail, Image + Tail, IMAGE_SIZE - Tail);
}

VOID
PlatformFirmwareUpdateGetInfo (PLATFORM_FIRMWARE_UPDATE_INFO *Info)
{
  Info->ImageSize = IMAGE_SIZE;
  Info->PreservationNotice = L"The update installs SG2044 firmware on SPI0 and preserves UEFI variables and PCIe settings.";
}

EFI_STATUS
PlatformFirmwareUpdateValidate (CONST VOID *Image, UINTN Size)
{
  SG2042_SPI_NOR Nor;
  BOOLEAN TableChanged;
  return CheckUpdate (&Nor, Image, Size, &TableChanged);
}

EFI_STATUS
PlatformFirmwareUpdate (CONST VOID *Buffer, UINTN Size, FIRMWARE_UPDATE_PROGRESS Progress, VOID *Context)
{
  CONST UINT8 *Image = Buffer;
  SG2042_SPI_NOR Nor;
  BOOLEAN TableChanged;
  EFI_STATUS Status = CheckUpdate (&Nor, Image, Size, &TableChanged);
  if (EFI_ERROR (Status)) { return Status; }
  UINT32 Tail = PENDING_TABLE + SIZE_4KB;
  CONST SOPHGO_FLASH_REGION Regions[] = {
    { SG2044_COREBOOT, PENDING_TABLE - SG2044_COREBOOT, SG2044_COREBOOT },
    { Tail, IMAGE_SIZE - Tail, Tail },
    { SG2044_FSBL, ReadUnaligned32 ((CONST VOID *)(Image + SG2044_TABLE + 40)), SG2044_FSBL },
    { PENDING_TABLE, TableChanged ? SIZE_4KB : 0, SG2044_TABLE },
    { SG2044_TABLE, SIZE_4KB, SG2044_TABLE },
    { PENDING_TABLE, SIZE_4KB, PENDING_TABLE }
  };
  return ProgramRegions (&Nor, Image, Regions, ARRAY_SIZE (Regions), Progress, Context);
}
