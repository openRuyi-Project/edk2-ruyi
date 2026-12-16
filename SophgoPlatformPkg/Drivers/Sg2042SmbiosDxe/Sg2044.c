/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Platform.h"
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>

CONST CHAR8 mCpuName[] = "SG2044 C920V2";
CONST UINT16 mMemoryDevices = 1;

UINT64 CpuClock (CONST VOID *Fdt)
{
  INT32 TopNode = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2044-top-syscon");
  INT32 ClockNode = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2044-clk");
  INT32 Length;
  CONST UINT32 *Osc = FdtGetProp (Fdt, TopNode, "clocks", &Length);
  if (!Osc || Length != sizeof (*Osc)) { return 0; }
  CONST UINT32 *Hz = FdtGetProp (Fdt, FdtNodeOffsetByPhandle (Fdt, Fdt32ToCpu (*Osc)),
                                 "clock-frequency", &Length);
  if (!Hz || Length != sizeof (*Hz)) { return 0; }
  UINTN Top, Clock;
  if (EFI_ERROR (FdtGetMmio (Fdt, TopNode, 0, EFI_PAGE_SIZE, &Top, NULL)) ||
      EFI_ERROR (FdtGetMmio (Fdt, ClockNode, 0, EFI_PAGE_SIZE, &Clock, NULL)) ||
      EFI_ERROR (FdtMapMmio (Top, EFI_PAGE_SIZE)) || EFI_ERROR (FdtMapMmio (Clock, EFI_PAGE_SIZE))) {
    return 0;
  }
  // The RP clock selects MPLL1 or FPLL0, each with its own divider.
  BOOLEAN Main = (MmioRead32 (Clock + 0x20) & BIT1) != 0;
  UINT32 Pll = MmioRead32 (Top + (Main ? 0xcc : 0xf4));
  UINT32 Div = MmioRead32 (Clock + (Main ? 0x4c : 0x50));
  UINT32 Factor = (Div & BIT3) ? MAX (1U, (Div >> 16) & 255) : 1;
  UINT32 Denominator = ((Pll >> 12) & 63) * (1 + ((Pll >> 18) & 7)) *
                        (1 + ((Pll >> 21) & 7)) * Factor;
  return Denominator ? (UINT64)Fdt32ToCpu (*Hz) * (Pll & 0xfff) / Denominator : 0;
}

EFI_STATUS MemoryDevice (BOOLEAN Pisces, UINTN Slot, UINT64 Total, UINT64 *MiB, SMBIOS_TABLE_TYPE17 *Memory,
                         CHAR8 *Locator, UINTN Size)
{
  *MiB = Total / SIZE_1MB;
  AsciiSPrint (Locator, Size, "Onboard LPDDR5X");
  Memory->TotalWidth = Memory->DataWidth = MAX_UINT16;
  Memory->FormFactor = MemoryFormFactorRowOfChips;
  Memory->MemoryType = MemoryTypeLpddr5;
  return EFI_SUCCESS;
}
