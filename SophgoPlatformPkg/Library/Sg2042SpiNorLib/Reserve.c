/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/Sg2042SpiNorLib.h>

#define REGULATOR_NODE_PREFIX  "regulator-"

STATIC EFI_STATUS
HoldClock (VOID *Tree, CONST CHAR8 *Name, CONST CHAR8 *Label, CONST UINT32 *Clock, INT32 ClockBytes)
{
  INT32 Node = FdtSubnodeOffset (Tree, 0, Name);
  if (Node >= 0) {
    INT32 Length;
    CONST VOID *Spec = FdtGetProp (Tree, Node, "clocks", &Length);
    if (!FdtNodeEnabled (Tree, Node) ||
        FdtStringListSearch (Tree, Node, "compatible", "regulator-fixed-clock") < 0 ||
        FdtStringListSearch (Tree, Node, "regulator-name", Label) != 0 ||
        Spec == NULL || Length != ClockBytes || CompareMem (Spec, Clock, Length) ||
        FdtGetProp (Tree, Node, "regulator-always-on", &Length) == NULL) {
      return EFI_COMPROMISED_DATA;
    }
    return EFI_SUCCESS;
  }

  if (Node != -FDT_ERR_NOTFOUND) {
    return EFI_COMPROMISED_DATA;
  }
  Node = FdtAddSubnode (Tree, 0, Name);
  if (Node < 0 ||
      FdtSetPropString (Tree, Node, "compatible", "regulator-fixed-clock") ||
      FdtSetPropString (Tree, Node, "regulator-name", Label) ||
      FdtSetProp (Tree, Node, "clocks", Clock, ClockBytes) ||
      FdtSetPropEmpty (Tree, Node, "regulator-always-on")) {
    return EFI_OUT_OF_RESOURCES;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
Sg2042SpiReserve (VOID *Fdt, INT32 Node, CONST CHAR8 *Label)
{
  CHAR8 Name[32];
  UINT32 Clock[2];
  INT32 ClockBytes;
  CONST VOID *Spec = FdtGetProp (Fdt, Node, "clocks", &ClockBytes);
  if (Spec == NULL || ClockBytes != sizeof (Clock) ||
      AsciiStrLen (Label) >= sizeof (Name) - sizeof (REGULATOR_NODE_PREFIX) + 1) {
    return EFI_COMPROMISED_DATA;
  }
  CopyMem (Clock, Spec, sizeof (Clock));
  CopyMem (Name, REGULATOR_NODE_PREFIX, sizeof (REGULATOR_NODE_PREFIX) - 1);
  CopyMem (Name + sizeof (REGULATOR_NODE_PREFIX) - 1, Label, AsciiStrSize (Label));

  // Publish the reservation and the independent shared-clock reference together.
  UINTN Size = FdtTotalSize (Fdt);
  VOID *Tree = AllocateCopyPool (Size, Fdt);
  if (Tree == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  EFI_STATUS Status = EFI_OUT_OF_RESOURCES;
  if (FdtSetPropString (Tree, Node, "status", "reserved") == 0) {
    Status = HoldClock (Tree, Name, Label, Clock, sizeof (Clock));
    if (!EFI_ERROR (Status)) {
      CopyMem (Fdt, Tree, Size);
    }
  }
  FreePool (Tree);
  return Status;
}
