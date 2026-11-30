/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/EqosBoardMacLib.h>
#include <Library/Sg2042MacLib.h>

EFI_STATUS
EqosBoardMac (CONST VOID *Fdt, INT32 Node, UINT8 Mac[6])
{
  return SgGmacAddress (Fdt, Node, TRUE, Mac);
}
