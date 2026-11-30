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

STATIC EFI_STATUS
CheckImage (CONST UINT8 *Image, UINTN Size)
{
  CONST COREBOOT_IMAGE_LAYOUT Layout = {
    "sophgo,srd3-10", "CONFIG_BOARD_SOPHGO_SRD3_10=y", NULL, 0x80200000, SIZE_8MB
  };
  if (Image == NULL || Size != IMAGE_SIZE) { return EFI_BAD_BUFFER_SIZE; }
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
  return CorebootImageValidateDtb (Rom + CBFS_OFFSET, SIZE_8MB - CBFS_OFFSET, &Layout,
                                   "sg2044-sophgo-srd3-10.dtb");
}

STATIC EFI_STATUS
CheckTarget (SG2042_SPI_NOR *Nor)
{
  CONST VOID *Fdt;
  RUYI_BOARD_INFO Info;
  UINT8 Table[SIZE_4KB];
  UINT32 Start;
  EFI_STATUS Status = FdtBoardInfoGet (&Info, &Fdt);
  if (EFI_ERROR (Status)) { return Status; }
  if (FdtStringListSearch (Fdt, 0, "compatible", "sophgo,srd3-10") < 0) { return EFI_UNSUPPORTED; }
  Status = Sg2044OpenBootFlash (Fdt, Nor);
  if (!EFI_ERROR (Status)) { Status = Sg2042SpiRead (Nor, SG2044_TABLE, sizeof (Table), Table); }
  if (EFI_ERROR (Status)) { return Status; }

  // Fresh NOR has no variable partition to migrate.
  UINTN Byte = 0;
  while (Byte < sizeof (Table) && Table[Byte] == 0xff) { Byte++; }
  if (Byte == sizeof (Table)) { return EFI_SUCCESS; }
  Status = Sg2044FindVariableStore (Table, &Start);
  if (EFI_ERROR (Status)) { return Status; }
  return Start == SG2044_VARIABLES ? EFI_SUCCESS : EFI_UNSUPPORTED;
}

VOID
PlatformFirmwareUpdateGetInfo (PLATFORM_FIRMWARE_UPDATE_INFO *Info)
{
  Info->ImageSize = IMAGE_SIZE;
  Info->PreservationNotice = L"The update installs SRD3-10 firmware on SPI0 and preserves UEFI variables and PCIe settings.";
}

EFI_STATUS
PlatformFirmwareUpdateValidate (CONST VOID *Image, UINTN Size)
{
  SG2042_SPI_NOR Nor;
  EFI_STATUS Status = CheckImage (Image, Size);
  return EFI_ERROR (Status) ? Status : CheckTarget (&Nor);
}

EFI_STATUS
PlatformFirmwareUpdate (CONST VOID *Buffer, UINTN Size, FIRMWARE_UPDATE_PROGRESS Progress, VOID *Context)
{
  CONST UINT8 *Image = Buffer;
  SG2042_SPI_NOR Nor;
  EFI_STATUS Status = CheckImage (Image, Size);
  if (!EFI_ERROR (Status)) { Status = CheckTarget (&Nor); }
  if (EFI_ERROR (Status)) { return Status; }
  CONST SOPHGO_FLASH_REGION Regions[] = {
    { SG2044_COREBOOT, SIZE_8MB },
    { SG2044_FSBL, ReadUnaligned32 ((CONST VOID *)(Image + SG2044_TABLE + 40)) },
    { SG2044_TABLE, SIZE_4KB }
  };
  return ProgramRegions (&Nor, Image, Regions, ARRAY_SIZE (Regions), Progress, Context);
}
