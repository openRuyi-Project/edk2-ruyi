/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/Sg2044BootFlashLib.h>

EFI_STATUS
Sg2044FindVariableStore (CONST UINT8 *Table, UINT32 *Start)
{
  UINTN Count = 0, Image = MAX_UINTN;
  UINT32 Begin = 0, End = 0;
  for (; (Count + 1) * SG2044_ENTRY_BYTES <= SIZE_4KB; Count++) {
    CONST UINT8 *P = Table + Count * SG2044_ENTRY_BYTES;
    if (ReadUnaligned32 ((CONST UINT32 *)P) != SG2042_SCP_MAGIC) { break; }
    UINT32 Off = ReadUnaligned32 ((CONST UINT32 *)(P + 36));
    UINT32 Size = ReadUnaligned32 ((CONST UINT32 *)(P + 40));
    if (!Size || Off > SIZE_64MB - 1 || Size > SIZE_64MB - Off) { return EFI_COMPROMISED_DATA; }
    UINT32 Skip;
    if (!CompareMem (P + 4, "ruyi-vars", sizeof ("ruyi-vars"))) {
      Skip = 0;
    } else if (!CompareMem (P + 4, "SG2044.fd", sizeof ("SG2044.fd"))) {
      Skip = SIZE_8MB;
    } else {
      continue;
    }
    if ((Image != MAX_UINTN) || (Off & (SIZE_4KB - 1)) || Size < Skip + SG2044_STORE_BYTES) {
      return EFI_COMPROMISED_DATA;
    }
    Image = Count;
    Begin = Off + Skip;
    End = Begin + SG2044_STORE_BYTES;
  }
  if (ReadUnaligned32 ((CONST UINT32 *)(Table + Count * SG2044_ENTRY_BYTES)) == SG2042_SCP_MAGIC) {
    return EFI_COMPROMISED_DATA;
  }
  if (Image == MAX_UINTN) { return EFI_NOT_FOUND; }
  if (Begin < SG2044_TABLE + SIZE_4KB && End > SG2044_TABLE) { return EFI_COMPROMISED_DATA; }
  for (UINTN I = 0; I < Count; I++) {
    if (I == Image) { continue; }
    CONST UINT8 *P = Table + I * SG2044_ENTRY_BYTES;
    UINT32 Off = ReadUnaligned32 ((CONST UINT32 *)(P + 36));
    UINT32 Size = ReadUnaligned32 ((CONST UINT32 *)(P + 40));
    if (Off < End && Off + Size > Begin) { return EFI_COMPROMISED_DATA; }
  }
  if (Begin != SG2044_VARIABLES) { return EFI_UNSUPPORTED; }
  *Start = Begin;
  return EFI_SUCCESS;
}

#define CLK_GATE_AHB_SPIFMC  118U

typedef struct {
  INT32         Node;
  UINTN         Base;
  UINTN         ClockBase;
} BOOT_FLASH_RESOURCES;

STATIC EFI_STATUS
GetBootFlashResources (CONST VOID *Fdt, BOOT_FLASH_RESOURCES *Boot)
{
  INT32 Node = FdtPathOffset (Fdt, "/soc/spi@7001000000");
  if (Node < 0 || FdtStringListSearch (Fdt, Node, "compatible", "sophgo,sg2044-spifmc-nor") < 0 ||
      !FdtNodeEnabled (Fdt, FdtParentOffset (Fdt, Node))) {
    return EFI_NOT_FOUND;
  }
  INT32 Length;
  if (!FdtNodeEnabled (Fdt, Node)) {
    CONST CHAR8 *State = FdtGetProp (Fdt, Node, "status", &Length);
    if (State == NULL || Length != sizeof ("reserved") || CompareMem (State, "reserved", sizeof ("reserved"))) {
      return EFI_NOT_FOUND;
    }
  }

  EFI_STATUS Status = FdtGetMmio (Fdt, Node, 0, EFI_PAGE_SIZE, &Boot->Base, NULL);
  if (EFI_ERROR (Status)) { return Status; }
  if (Boot->Base != 0x7001000000ULL) { return EFI_UNSUPPORTED; }
  CONST UINT32 *Clocks = FdtGetProp (Fdt, Node, "clocks", &Length);
  if (!Clocks || Length != 2 * sizeof (*Clocks) || Fdt32ToCpu (Clocks[1]) != CLK_GATE_AHB_SPIFMC) {
    return EFI_UNSUPPORTED;
  }
  INT32 Provider = FdtNodeOffsetByPhandle (Fdt, Fdt32ToCpu (Clocks[0]));
  if (!FdtNodeEnabled (Fdt, Provider) ||
      FdtStringListSearch (Fdt, Provider, "compatible", "sophgo,sg2044-clk") < 0) {
    return EFI_UNSUPPORTED;
  }
  CONST UINT32 *Cells = FdtGetProp (Fdt, Provider, "#clock-cells", &Length);
  if (Cells == NULL || Length != sizeof (*Cells) || Fdt32ToCpu (*Cells) != 1) {
    return EFI_COMPROMISED_DATA;
  }
  Status = FdtGetMmio (Fdt, Provider, 0, EFI_PAGE_SIZE, &Boot->ClockBase, NULL);
  if (EFI_ERROR (Status)) { return Status; }
  if (Boot->ClockBase & EFI_PAGE_MASK) { return EFI_UNSUPPORTED; }
  Boot->Node = Node;
  return EFI_SUCCESS;
}

EFI_STATUS
Sg2044OpenBootFlash (CONST VOID *Fdt, SG2042_SPI_NOR *Nor)
{
  BOOT_FLASH_RESOURCES Boot;
  EFI_STATUS Status = GetBootFlashResources (Fdt, &Boot);
  if (EFI_ERROR (Status)) { return Status; }
  Status = FdtMapMmio (Boot.ClockBase, EFI_PAGE_SIZE);
  if (!EFI_ERROR (Status)) { Status = FdtMapMmio (Boot.Base, EFI_PAGE_SIZE); }
  if (EFI_ERROR (Status)) { return Status; }

  Nor->Base = Boot.Base;
  Nor->Gate = Boot.ClockBase + 4;
  Nor->Sg2044 = TRUE;
  MmioOr32 (Nor->Gate, SG2044_SPIFMC_GATE);
  UINT8 Id[3];
  return Sg2042SpiReadId (Nor, Id);
}

EFI_STATUS
Sg2044ReserveBootFlash (VOID *Fdt)
{
  BOOT_FLASH_RESOURCES Boot;
  EFI_STATUS Status = GetBootFlashResources (Fdt, &Boot);
  if (EFI_ERROR (Status)) { return Status; }

  return Sg2042SpiReserve (Fdt, Boot.Node, "firmware-spi0");
}
