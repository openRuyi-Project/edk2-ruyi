/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/CpuMmioAddressLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/SophgoMmcClockLib.h>

#define FPLL0_HIGH  0xf4
#define EMMC_DIV    0x108
#define SD_DIV      0x110

STATIC
EFI_STATUS
MapRegisters (CONST VOID *Fdt, INT32 Node, UINTN Minimum, UINTN *Base)
{
  UINTN       Size;
  EFI_STATUS  Status;

  Status = FdtGetMmio (Fdt, Node, 0, Minimum, Base, &Size);
  if (!EFI_ERROR (Status)) {
    Status = FdtMapMmio (*Base, Size);
  }
  return Status;
}

EFI_STATUS
SophgoMmcEnableClock (
  IN  CONST VOID  *Fdt,
  IN  BOOLEAN     Embedded,
  OUT UINT32      *BaseClockMHz
  )
{
  INT32         ClockNode, Syscon, Osc, Len;
  CONST UINT32  *Cells;
  UINTN         Clocks, Top;
  UINT32        Pll, Div, Factor, RefDiv;
  UINT64        Rate, Denominator;
  EFI_STATUS    Status;

  ClockNode = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2044-clk");
  Syscon = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2044-top-syscon");
  if ((ClockNode < 0) || (Syscon < 0)) {
    return EFI_NOT_FOUND;
  }
  Cells = FdtGetProp (Fdt, Syscon, "clocks", &Len);
  if ((Cells == NULL) || (Len != sizeof (*Cells))) {
    return EFI_COMPROMISED_DATA;
  }
  Osc = FdtNodeOffsetByPhandle (Fdt, Fdt32ToCpu (*Cells));
  if (Osc < 0) {
    return EFI_NOT_FOUND;
  }
  Cells = FdtGetProp (Fdt, Osc, "clock-frequency", &Len);
  if ((Cells == NULL) || (Len != sizeof (*Cells))) {
    return EFI_COMPROMISED_DATA;
  }
  Status = MapRegisters (Fdt, Syscon, FPLL0_HIGH + 4, &Top);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  Status = MapRegisters (Fdt, ClockNode, SD_DIV + 4, &Clocks);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Pll = MmioRead32 (CpuMmioAddress (Top) + FPLL0_HIGH);
  Clocks = CpuMmioAddress (Clocks);
  Div = MmioRead32 (Clocks + (Embedded ? EMMC_DIV : SD_DIV));
  Factor = (Div & BIT3) ? MAX (1U, Div >> 16) : 5;
  RefDiv = (Pll >> 12) & 0x3f;
  Denominator = (UINT64)RefDiv * (1 + ((Pll >> 18) & 7)) * (1 + ((Pll >> 21) & 7)) * Factor;
  if (Denominator == 0) {
    return EFI_DEVICE_ERROR;
  }
  Rate = (UINT64)Fdt32ToCpu (*Cells) * (Pll & 0xfff) / Denominator;
  if (Rate == 0) {
    return EFI_DEVICE_ERROR;
  }
  *BaseClockMHz = (UINT32)((Rate + 999999) / 1000000);
  if (Embedded) {
    MmioOr32 (Clocks + 4, BIT31);
    MmioOr32 (Clocks + 8, BIT0 | BIT1);
  } else {
    MmioOr32 (Clocks + 8, BIT2 | BIT3 | BIT4);
  }
  return EFI_SUCCESS;
}
