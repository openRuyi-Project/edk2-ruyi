/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "LargeBar.h"
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtLib.h>
#include <Library/MemoryAllocationLib.h>

// Property values from Linux sg2044-sophgo-srd3-10-lb.dts, in DT cell order.
STATIC CONST UINT32 mRanges[] = {
  0x01000000, 0, 0,          0,    0x50000000, 0,    0x00100000,
  0x02000000, 0, 0x58000000, 0,    0x58000000, 0,    0x08000000,
  0x43000000, 0x40, 0,       0x40, 0,          0x20, 0
};
STATIC CONST CHAR8 mCompatible[] = "sophgo,srd3-10-lb\0sophgo,srd3-10\0sophgo,sg2044";

EFI_STATUS
Srd310LargeBarTree (CONST VOID *Original, VOID **Result)
{
  *Result = NULL;
  if (FdtStringListSearch (Original, 0, "compatible", "sophgo,srd3-10") < 0) {
    return EFI_UNSUPPORTED;
  }
  UINTN Size = FdtTotalSize (Original);
  VOID *Tree = AllocateCopyPool (Size, Original);
  if (Tree == NULL) { return EFI_OUT_OF_RESOURCES; }

  EFI_STATUS Status = EFI_COMPROMISED_DATA;
  INT32 Node = FdtPathOffset (Tree, "/soc/pcie@6c00400000");
  INT32 Len, Index = FdtStringListSearch (Tree, Node, "reg-names", "config");
  FDT_PROPERTY *Reg = FdtGetPropertyW (Tree, Node, "reg", &Len);
  if (Index < 0 || Reg == NULL || Len != 16 * sizeof (UINT32) || Index >= 4) { goto Error; }
  UINT32 *Address = (UINT32 *)Reg->Data + Index * 4;
  Address[0] = 0;
  Address[1] = CpuToFdt32 (0x40000000);
  UINT32 Ranges[ARRAY_SIZE (mRanges)];
  for (UINTN I = 0; I < ARRAY_SIZE (Ranges); I++) { Ranges[I] = CpuToFdt32 (mRanges[I]); }
  if (FdtSetProp (Tree, Node, "ranges", Ranges, sizeof (Ranges))) { goto Error; }
  Node = FdtPathOffset (Tree, "/soc/pcie@6c00000000");
  if (Node < 0) { goto Error; }
  Status = EFI_OUT_OF_RESOURCES;
  if (FdtSetPropString (Tree, Node, "status", "disabled") ||
      FdtSetPropString (Tree, 0, "model", "Sophgo SG2044 SRD3-10-LB") ||
      FdtSetProp (Tree, 0, "compatible", mCompatible, sizeof (mCompatible))) {
    goto Error;
  }
  *Result = Tree;
  return EFI_SUCCESS;
Error:
  FreePool (Tree);
  return Status;
}
