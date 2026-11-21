/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Guid/FdtHob.h>
#include <Guid/NvVarStoreFormatted.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/IoLib.h>
#include <Library/NvStorageLib.h>
#include <Library/PcdLib.h>
#include <Library/Sg2042SpiNorLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define PART_TABLE    0x80000
#define PART_BYTES    56
#define VAR_OFFSET    SIZE_8MB
#define STORE_BYTES   (3 * SIZE_64KB)

STATIC SG2042_SPI_NOR mNor = { .Sg2044 = TRUE };
STATIC UINT32 mStart;

STATIC BOOLEAN
InStore (UINT32 Offset, UINTN Size)
{
  return Offset >= mStart && Offset - mStart < STORE_BYTES && Size <= STORE_BYTES - (Offset - mStart);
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

STATIC EFI_STATUS
FindStore (CONST UINT8 *Table, UINT32 *Start)
{
  UINTN Count = 0, Image = MAX_UINTN;
  UINT32 Begin = 0, End = 0;
  for (; (Count + 1) * PART_BYTES <= SIZE_4KB; Count++) {
    CONST UINT8 *P = Table + Count * PART_BYTES;
    if (ReadUnaligned32 ((CONST UINT32 *)P) != SG2042_SCP_MAGIC) { break; }
    UINT32 Off = ReadUnaligned32 ((CONST UINT32 *)(P + 36));
    UINT32 Size = ReadUnaligned32 ((CONST UINT32 *)(P + 40));
    if (!Size || Off > SIZE_64MB - 1 || Size > SIZE_64MB - Off) { return EFI_COMPROMISED_DATA; }
    if (CompareMem (P + 4, "SG2044.fd", sizeof ("SG2044.fd")) != 0) { continue; }
    if ((Image != MAX_UINTN) || (Off & (SIZE_4KB - 1)) || Size < VAR_OFFSET + STORE_BYTES) {
      return EFI_COMPROMISED_DATA;
    }
    Image = Count;
    Begin = Off + VAR_OFFSET;
    End = Begin + STORE_BYTES;
  }
  if (ReadUnaligned32 ((CONST UINT32 *)(Table + Count * PART_BYTES)) == SG2042_SCP_MAGIC) {
    return EFI_COMPROMISED_DATA;
  }
  if (Image == MAX_UINTN) { return EFI_NOT_FOUND; }
  if (Begin < PART_TABLE + SIZE_4KB && End > PART_TABLE) { return EFI_COMPROMISED_DATA; }
  for (UINTN I = 0; I < Count; I++) {
    if (I == Image) { continue; }
    CONST UINT8 *P = Table + I * PART_BYTES;
    UINT32 Off = ReadUnaligned32 ((CONST UINT32 *)(P + 36));
    UINT32 Size = ReadUnaligned32 ((CONST UINT32 *)(P + 40));
    if (Off < End && Off + Size > Begin) { return EFI_COMPROMISED_DATA; }
  }
  *Start = Begin;
  return EFI_SUCCESS;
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
  INT32 Node = FdtPathOffset (Fdt, "/soc/spi@7001000000");
  if (!FdtNodeEnabled (Fdt, Node) || FdtStringListSearch (Fdt, Node, "compatible", "sophgo,sg2044-spifmc-nor") < 0) {
    return EFI_NOT_FOUND;
  }
  EFI_STATUS Status = FdtGetMmio (Fdt, Node, 0, EFI_PAGE_SIZE, &mNor.Base, NULL);
  if (EFI_ERROR (Status)) { return Status; }
  Node = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2044-clk");
  UINTN Clock;
  Status = FdtGetMmio (Fdt, Node, 0, 8, &Clock, NULL);
  if (!EFI_ERROR (Status)) { Status = FdtMapMmio (Clock, EFI_PAGE_SIZE); }
  if (!EFI_ERROR (Status)) { Status = FdtMapMmio (mNor.Base, EFI_PAGE_SIZE); }
  if (EFI_ERROR (Status)) { return Status; }
  mNor.Gate = Clock + 4;
  MmioOr32 (mNor.Gate, BIT5);
  UINT8 Id[3], Table[SIZE_4KB];
  Status = Sg2042SpiReadId (&mNor, Id);
  if (!EFI_ERROR (Status)) { Status = Sg2042SpiRead (&mNor, PART_TABLE, sizeof (Table), Table); }
  if (!EFI_ERROR (Status)) { Status = FindStore (Table, &mStart); }
  if (EFI_ERROR (Status)) { return Status; }
  // Linux owns the controller after ExitBootServices. FVB writes are then locked.
  return NvStorageInstallLayout (&Ops, mStart, NULL, &Layout, FALSE, TRUE);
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
