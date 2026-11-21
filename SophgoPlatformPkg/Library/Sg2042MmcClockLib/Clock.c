/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/CpuMmioAddressLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/SophgoMmcClockLib.h>
#include <Library/Sg2042ClockLib.h>

EFI_STATUS
SophgoMmcEnableClock (
  IN  CONST VOID  *Fdt,
  IN  BOOLEAN     Embedded,
  OUT UINT32      *BaseClockMHz
  )
{
  INT32       Node;
  UINTN       Base;
  UINTN       Size;
  UINT64      Rate;
  EFI_STATUS  Status;

  Node = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2042-clkgen");
  Status = FdtGetMmio (Fdt, Node, 0, 8, &Base, &Size);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = FdtMapMmio (Base, Size);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Rate = Sg2042GetClockRate (Fdt, Embedded ? Sg2042EmmcClock : Sg2042SdClock);
  if (Rate == 0) {
    return EFI_DEVICE_ERROR;
  }
  *BaseClockMHz = (UINT32)((Rate + 999999) / 1000000);
  MmioOr32 (CpuMmioAddress (Base) + 4, Embedded ? (BIT2 | BIT3 | BIT4) : (BIT5 | BIT6 | BIT7));
  return EFI_SUCCESS;
}
