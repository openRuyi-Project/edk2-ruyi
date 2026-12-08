/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Guid/FdtHob.h>
#include <Guid/NvVarStoreFormatted.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/NvStorageLib.h>
#include <Library/PcdLib.h>
#include <Library/Sg2044BootFlashLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeLib.h>

STATIC SG2042_SPI_NOR mNor = { .Sg2044 = TRUE };
STATIC UINT32 mStart;

STATIC BOOLEAN
InStore (UINT32 Offset, UINTN Size)
{
  return Offset >= mStart && Offset - mStart < SG2044_STORE_BYTES && Size <= SG2044_STORE_BYTES - (Offset - mStart);
}

STATIC EFI_STATUS
Read (VOID *Context, UINT32 Offset, UINTN Size, VOID *Data)
{
  return InStore (Offset, Size) ? Sg2042SpiRead (&mNor, Offset, Size, Data) : EFI_INVALID_PARAMETER;
}

STATIC EFI_STATUS
Write (VOID *Context, UINT32 Offset, UINTN Size, CONST VOID *Data)
{
  return InStore (Offset, Size) ? Sg2042SpiProgram (&mNor, Offset, Size, Data) : EFI_INVALID_PARAMETER;
}

STATIC EFI_STATUS
Erase (VOID *Context, UINT32 Offset)
{
  return InStore (Offset, SIZE_4KB) ? Sg2042SpiErase (&mNor, Offset) : EFI_INVALID_PARAMETER;
}

STATIC VOID
ConvertFlash (VOID)
{
  if (EFI_ERROR (EfiConvertPointer (0, (VOID **)&mNor.Base)) ||
      EFI_ERROR (EfiConvertPointer (0, (VOID **)&mNor.Gate))) {
    mNor.Base = 0;
    mNor.Gate = 0;
  }
}

STATIC EFI_STATUS
InstallBoardStore (VOID)
{
  CONST NV_FVB_LAYOUT Layout = { SIZE_64KB, SIZE_64KB, SIZE_64KB, TRUE };
  CONST NV_FLASH_OPS Ops = { Read, Write, Erase, NULL };
  VOID *Hob = GetFirstGuidHob (&gFdtHobGuid);
  if (Hob == NULL || GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (UINT64)) { return EFI_NOT_FOUND; }
  VOID *Fdt = (VOID *)(UINTN)ReadUnaligned64 (GET_GUID_HOB_DATA (Hob));
  if (Fdt == NULL || FdtCheckHeader (Fdt)) { return EFI_COMPROMISED_DATA; }
  UINT8 Table[SIZE_4KB];
  EFI_STATUS Status = Sg2044ReserveBootFlash (Fdt);
  if (!EFI_ERROR (Status)) { Status = Sg2044OpenBootFlash (Fdt, &mNor); }
  if (!EFI_ERROR (Status)) { Status = Sg2042SpiRead (&mNor, SG2044_TABLE, sizeof (Table), Table); }
  if (!EFI_ERROR (Status)) { Status = Sg2044FindVariableStore (Table, &mStart); }
  if (EFI_ERROR (Status)) { return Status; }
  // Both pages were registered as MMIO by Sg2044OpenBootFlash.
  UINT64 Attributes = EFI_MEMORY_UC | EFI_MEMORY_RUNTIME;
  Status = gDS->SetMemorySpaceAttributes (mNor.Base, EFI_PAGE_SIZE, Attributes);
  if (!EFI_ERROR (Status)) {
    Status = gDS->SetMemorySpaceAttributes (mNor.Gate & ~(UINTN)EFI_PAGE_MASK, EFI_PAGE_SIZE, Attributes);
  }
  BOOLEAN BootOnly = EFI_ERROR (Status);
  if (BootOnly) {
    DEBUG ((DEBUG_WARN, "SG2044 SPI0 runtime MMIO unavailable (%r), limiting writes to boot services\n", Status));
  }
  return NvStorageInstallLayout (&Ops, mStart, BootOnly ? NULL : ConvertFlash, &Layout, FALSE, BootOnly);
}

EFI_STATUS EFIAPI
Sg2044NvEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_STATUS Status = InstallBoardStore ();
  if (!EFI_ERROR (Status)) { return Status; }
  DEBUG ((DEBUG_WARN, "SG2044 board variable store unavailable (%r), using RAM\n", Status));
  Status = PcdSetBoolS (PcdEmuVariableNvModeEnable, TRUE);
  if (EFI_ERROR (Status)) { return Status; }
  EFI_HANDLE Handle = NULL;
  return gBS->InstallMultipleProtocolInterfaces (&Handle, &gRuyiNvFvbReadyGuid, NULL,
                                                 &gEdkiiNvVarStoreFormattedGuid, NULL, NULL);
}
