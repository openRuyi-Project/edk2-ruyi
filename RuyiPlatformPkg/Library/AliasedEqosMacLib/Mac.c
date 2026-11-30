/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/EqosBoardMacLib.h>
#include <Library/FdtLib.h>
#include <Library/PlatformMacAddressLib.h>
#include <Library/PrintLib.h>

EFI_STATUS
EqosBoardMac (
  CONST VOID  *Fdt,
  INT32       Node,
  UINT8       Mac[6]
  )
{
  INT32  Aliases = FdtPathOffset (Fdt, "/aliases");

  if (Aliases < 0) {
    return EFI_NOT_FOUND;
  }

  for (UINTN Index = 0; Index < 16; Index++) {
    CHAR8        Name[24];
    INT32        Length;
    CONST CHAR8  *Path;

    AsciiSPrint (Name, sizeof (Name), "ethernet%u", Index);
    Path = FdtGetProp (Fdt, Aliases, Name, &Length);
    if (Path && (Length > 1) && (Path[Length - 1] == '\0') &&
        (FdtPathOffset (Fdt, Path) == Node))
    {
      return PlatformGetMacAddress (Index, Mac);
    }
  }

  return EFI_NOT_FOUND;
}
