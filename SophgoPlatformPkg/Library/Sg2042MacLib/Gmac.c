/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CpuMmioAddressLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/Sg2042MacLib.h>

STATIC BOOLEAN
ReadProperty (CONST VOID *Fdt, INT32 Node, CONST CHAR8 *Name, UINT8 Mac[6])
{
  INT32 Size;
  CONST UINT8 *Prop = FdtGetProp (Fdt, Node, Name, &Size);
  if (Size != 6 || !Sg2042ValidMac (Prop)) { return FALSE; }
  CopyMem (Mac, Prop, 6);
  return TRUE;
}

EFI_STATUS
SgGmacAddress (CONST VOID *Fdt, INT32 Node, BOOLEAN Sg2044, UINT8 Mac[6])
{
  UINTN Base, Gate, Size;
  CONST CHAR8 *Controller = Sg2044 ? "sophgo,sg2044-clk" : "sophgo,sg2042-clkgen";
  UINTN GateOffset = Sg2044 ? sizeof (UINT32) : 0;
  UINT32 GateMask = Sg2044 ? BIT28 : BIT31;
  INT32 Clk = FdtNodeOffsetByCompatible (Fdt, -1, Controller);
  EFI_STATUS Status = FdtGetMmio (Fdt, Node, 0, 0x308, &Base, &Size);
  if (EFI_ERROR (Status)) { return Status; }
  if (ReadProperty (Fdt, Node, "mac-address", Mac) || ReadProperty (Fdt, Node, "local-mac-address", Mac)) {
    return EFI_SUCCESS;
  }
  Status = FdtMapMmio (Base, Size);
  if (EFI_ERROR (Status)) { return Status; }
  Status = FdtGetMmio (Fdt, Clk, 0, GateOffset + sizeof (UINT32), &Gate, NULL);
  if (EFI_ERROR (Status)) { return Status; }
  Gate += GateOffset;
  Status = FdtMapMmio (Gate, sizeof (UINT32));
  if (EFI_ERROR (Status)) { return Status; }

  // MAC address slot zero on the DWMAC. Only its AXI gate is needed to read it.
  UINTN Port = Base;
  Base = CpuMmioAddress (Base);
  Gate = CpuMmioAddress (Gate);
  UINT32 Saved = MmioRead32 (Gate);
  MmioOr32 (Gate, GateMask);
  UINT32 Low = MmioRead32 (Base + 0x304);
  UINT16 High = (UINT16)MmioRead32 (Base + 0x300);
  if (!(Saved & GateMask)) { MmioAnd32 (Gate, ~GateMask); }
  CopyMem (Mac, &Low, sizeof (Low));
  CopyMem (Mac + 4, &High, sizeof (High));
  if (!Sg2042ValidMac (Mac)) {
    Status = Sg2042FallbackMac (&Port, sizeof (Port), TRUE, Mac);
    if (EFI_ERROR (Status)) { return Status; }
  }
  DEBUG ((DEBUG_INFO, "GMAC %lx MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
          (UINT64)Port, Mac[0], Mac[1], Mac[2], Mac[3], Mac[4], Mac[5]));
  return EFI_SUCCESS;
}
