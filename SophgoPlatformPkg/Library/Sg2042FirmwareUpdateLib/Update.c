/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CorebootImageLib.h>
#include <Library/CpuMmioAddressLib.h>
#include <Library/FdtBoardInfoLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/NvFvbLib.h>
#include <Library/PlatformFirmwareUpdateLib.h>
#include <Library/Sg2042SpiNorLib.h>
#include <Library/UefiBootServicesTableLib.h>

#include "Internal.h"

#define FIP_OFFSET    0x30000U
#define FIP_MAGIC     0xaa640001U
#define ZSBL_OFFSET   SIZE_8MB

// The Setup updater programs one boot flash. Pisces requires both SPI1 and SPI3.
STATIC CONST struct { CONST CHAR8 *Name; CONST CHAR8 *Compatible; } mUpdateBoards[] = {
  { "sg2042-evb-v1.dtb", "sophgo,sg2042-evb-v1" },
  { "sg2042-milkv-pioneer.dtb", "milkv,pioneer" },
  { "sg2042-evb-v2.dtb", "sophgo,sg2042-evb-v2" }
};

STATIC EFI_STATUS
ValidateImage (CONST UINT8 *Image, UINTN Size)
{
  if (Image == NULL || Size != SIZE_16MB) { return EFI_BAD_BUFFER_SIZE; }
  CONST UINT8 *Table = Image + SG2042_SCP_TABLE;
  UINT32 FipSize = ReadUnaligned32 ((CONST VOID *)(Table + 40));
  CONST UINT8 *Rom = Image + ZSBL_OFFSET;
  if (FipSize < 16 || FipSize > SG2042_SCP_TABLE - FIP_OFFSET ||
      ReadUnaligned32 ((CONST VOID *)(Image + FIP_OFFSET)) != FIP_MAGIC ||
      !EntryMatches (Table, "fip.bin", FIP_OFFSET, FipSize, 0) ||
      !EntryMatches (Table + SCP_ENTRY_SIZE, "ruyi-vars", SG2042_VARIABLE_BASE, NV_TOTAL_SIZE, 0) ||
      !EntryMatches (Table + 2 * SCP_ENTRY_SIZE, "zsbl.bin", ZSBL_OFFSET, SIZE_8MB, 0x40000000) ||
      ReadUnaligned32 ((CONST VOID *)(Table + 3 * SCP_ENTRY_SIZE)) != MAX_UINT32) {
    return EFI_COMPROMISED_DATA;
  }
  EFI_STATUS MapStatus = ValidateRomMap (Rom);
  if (EFI_ERROR (MapStatus)) { return MapStatus; }

  for (UINTN I = 0; I < ARRAY_SIZE (mUpdateBoards); I++) {
    COREBOOT_IMAGE_LAYOUT Layout = {
      mUpdateBoards[I].Compatible, "CONFIG_BOARD_SOPHGO_SG2042=y", NULL, 0x02000000, SIZE_8MB
    };
    EFI_STATUS Status = CorebootImageValidateDtb (Rom + CBFS_OFFSET, SIZE_8MB - CBFS_OFFSET, &Layout, mUpdateBoards[I].Name);
    if (EFI_ERROR (Status)) { return Status; }
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
GetUpdateFdt (CONST VOID **Fdt)
{
  RUYI_BOARD_INFO Info;
  EFI_STATUS Status = FdtBoardInfoGet (&Info, Fdt);
  if (EFI_ERROR (Status)) { return Status; }
  if (FdtStringListSearch (*Fdt, 0, "compatible", "sophgo,sg2042-pisces") >= 0) {
    return EFI_UNSUPPORTED;
  }

  for (UINTN I = 0; I < ARRAY_SIZE (mUpdateBoards); I++) {
    if (FdtStringListSearch (*Fdt, 0, "compatible", mUpdateBoards[I].Compatible) == 0) {
      return EFI_SUCCESS;
    }
  }
  return EFI_UNSUPPORTED;
}

STATIC EFI_STATUS
GetBootFlash (SG2042_SPI_NOR *Nor)
{
  CONST VOID *Fdt;
  UINT8 Id[3];
  INT32 Node = -1;
  EFI_STATUS Status = GetUpdateFdt (&Fdt);
  if (EFI_ERROR (Status)) { return Status; }
  while ((Node = FdtNodeOffsetByCompatible (Fdt, Node, "sophgo,sg2042-spifmc-nor")) >= 0) {
    if (!EFI_ERROR (FdtGetMmio (Fdt, Node, 0, SIZE_4KB, &Nor->Base, NULL)) &&
        Nor->Base == SG2042_FIRMWARE_SPI) { break; }
  }
  if (Node < 0 || FdtStringListSearch (Fdt, Node, "status", "reserved") < 0) { return EFI_NOT_FOUND; }
  Node = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2042-clkgen");
  Status = FdtGetMmio (Fdt, Node, 0, sizeof (UINT32), &Nor->Gate, NULL);
  if (EFI_ERROR (Status)) { return Status; }
  Status = FdtMapMmio (Nor->Gate, EFI_PAGE_SIZE);
  if (EFI_ERROR (Status)) { return Status; }
  Status = FdtMapMmio (Nor->Base, EFI_PAGE_SIZE);
  if (EFI_ERROR (Status)) { return Status; }
  MmioOr32 (CpuMmioAddress (Nor->Gate), SG2042_SPIFMC_GATE);
  return Sg2042SpiReadId (Nor, Id);
}

VOID
PlatformFirmwareUpdateGetInfo (PLATFORM_FIRMWARE_UPDATE_INFO *Info)
{
  CONST VOID *Fdt;

  if (EFI_ERROR (GetUpdateFdt (&Fdt))) {
    Info->ImageSize = 0;
    Info->PreservationNotice = NULL;
    return;
  }
  Info->ImageSize = SIZE_16MB;
  Info->PreservationNotice = L"The update writes the SCP firmware, coreboot and partition table on SPI1. It preserves SPI1 variables. Re-enter settings previously stored on SPI0.";
}

EFI_STATUS
PlatformFirmwareUpdateValidate (CONST VOID *Image, UINTN Size)
{
  SG2042_SPI_NOR Nor = { 0 };
  EFI_STATUS Status = ValidateImage (Image, Size);
  return EFI_ERROR (Status) ? Status : GetBootFlash (&Nor);
}

EFI_STATUS
PlatformFirmwareUpdate (
  CONST VOID *Buffer, UINTN Size, FIRMWARE_UPDATE_PROGRESS Progress, VOID *Context
  )
{
  CONST UINT8 *Image = Buffer;
  SG2042_SPI_NOR Nor = { 0 };
  EFI_STATUS Status = ValidateImage (Image, Size);
  if (EFI_ERROR (Status)) { return Status; }
  Status = GetBootFlash (&Nor);
  if (EFI_ERROR (Status)) { return Status; }

  UINT32 FipSize = ReadUnaligned32 ((CONST VOID *)(Image + SG2042_SCP_TABLE + 40));
  // Commit the SCP partition table after both boot files have been verified.
  CONST SOPHGO_FLASH_REGION Regions[] = {
    { ZSBL_OFFSET, SIZE_8MB, ZSBL_OFFSET }, { FIP_OFFSET, FipSize, FIP_OFFSET },
    { SG2042_SCP_TABLE, SIZE_4KB, SG2042_SCP_TABLE }
  };
  return ProgramRegions (&Nor, Image, Regions, ARRAY_SIZE (Regions), Progress, Context);
}
