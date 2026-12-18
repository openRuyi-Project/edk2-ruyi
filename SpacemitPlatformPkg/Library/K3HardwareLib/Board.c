/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Guid/FdtHob.h>
#include <Library/BaseLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/K3HardwareLib.h>

STATIC CONST K3_BOARD_INFO  mBoards[] = {
  {
    .Compatible    = "spacemit,k3-pico-itx",
    .ProductName   = "SpacemiT K3 Pico ITX",
    .EepromProduct = "k3-pico-itx",
    .DtbName       = "k3-pico-itx.dtb",
    .HasEc         = TRUE
  },
  {
    .Compatible    = "spacemit,k3-com260-ifx",
    .ProductName   = "SpacemiT K3 CoM260 IFX",
    .EepromProduct = "k3_com260_ifx",
    .DtbName       = "k3-com260-ifx.dtb",
    .FirmwareUsbA  = TRUE
  }
};

CONST K3_BOARD_INFO *
K3GetBoardInfo (
  OUT CONST VOID  **Fdt OPTIONAL
  )
{
  EFI_HOB_GUID_TYPE  *Hob;
  CONST VOID         *Tree;

  Hob = GetFirstGuidHob (&gFdtHobGuid);
  if (!Hob || (GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (UINT64))) {
    return NULL;
  }

  Tree = (CONST VOID *)(UINTN)ReadUnaligned64 (GET_GUID_HOB_DATA (Hob));
  if (!Tree || FdtCheckHeader (Tree) || (FdtTotalSize (Tree) > SIZE_1MB)) {
    return NULL;
  }

  for (UINTN Index = 0; Index < ARRAY_SIZE (mBoards); Index++) {
    if (FdtStringListSearch (Tree, 0, "compatible", mBoards[Index].Compatible) == 0) {
      if (Fdt != NULL) {
        *Fdt = Tree;
      }

      return &mBoards[Index];
    }
  }

  return NULL;
}
