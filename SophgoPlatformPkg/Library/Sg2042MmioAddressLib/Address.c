/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/CpuMmioAddressLib.h>
#include <Library/BaseLib.h>
#include <Register/RiscV64/RiscVEncoding.h>

UINTN
EFIAPI
CpuMmioAddress (
  IN UINTN  Address
  )
{
  // Use canonical Sv39 aliases for CPU access to both PCIe windows.
  if ((((Address >= 0x4000000000ULL) && (Address < 0x5000000000ULL)) ||
       ((Address >= 0x7000000000ULL) && (Address < 0x7100000000ULL)) ||
       ((Address >= 0xc000000000ULL) && (Address < 0xc400000000ULL)) ||
       ((Address >= 0xf060000000ULL) && (Address < 0xf060800000ULL))) &&
      ((RiscVGetSupervisorAddressTranslationRegister () >> SATP64_MODE_SHIFT) == SATP_MODE_SV39))
  {
    return Address | ~(BIT39 - 1);
  }

  return Address;
}
