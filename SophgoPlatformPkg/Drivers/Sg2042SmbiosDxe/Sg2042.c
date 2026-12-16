/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "Platform.h"
#include <Library/BaseLib.h>
#include <Library/CpuMmioAddressLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include <Library/Sg2042ClockLib.h>

CONST CHAR8 mCpuName[] = "SG2042 C920V1";
CONST UINT16 mMemoryDevices = 4;

UINT64 CpuClock (CONST VOID *Fdt)
{
  return Sg2042GetClockRate (Fdt, Sg2042CpuClock);
}

EFI_STATUS MemoryDevice (BOOLEAN Pisces, UINTN Slot, UINT64 Total, UINT64 *MiB, SMBIOS_TABLE_TYPE17 *Memory,
                         CHAR8 *Locator, UINTN Size)
{
  EFI_STATUS Status = FdtMapMmio (0x7030010000ULL, EFI_PAGE_SIZE);
  if (EFI_ERROR (Status)) { return Status; }
  if (Pisces) {
    // Installed DIMM capacity can exceed the mapped channel size.
    UINTN Register = Slot < 4 ? 0x7030010228ULL : 0x7030010224ULL;
    UINT32 Geometry = MmioRead32 (CpuMmioAddress (Register));
    UINT32 GiB = (Geometry >> (8 * (Slot % 4))) & 0xff;
    *MiB = GiB == 0xff ? MAX_UINT64 : (UINT64)GiB * 1024;
    AsciiSPrint (Locator, Size, "Socket %u DIMM %u", (UINT32)(Slot / 4), (UINT32)(Slot % 4));
  } else {
    UINT32 Geometry = MmioRead32 (CpuMmioAddress (0x7030010054ULL));
    UINT32 Code = (Geometry >> (8 * Slot)) & 255;
    if (Code != 41 && (Code < 4 || Code > 20)) { return EFI_COMPROMISED_DATA; }
    *MiB = Code == 41 ? 0 : LShiftU64 (1, 20 - Code);
    AsciiSPrint (Locator, Size, "DDR channel %u", (UINT32)Slot);
  }
  Memory->TotalWidth = Memory->DataWidth = 64;
  Memory->FormFactor = MemoryFormFactorDimm;
  Memory->MemoryType = MemoryTypeDdr4;
  return EFI_SUCCESS;
}
