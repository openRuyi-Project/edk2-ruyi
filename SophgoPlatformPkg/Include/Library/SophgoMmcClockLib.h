/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#ifndef SOPHGO_MMC_CLOCK_LIB_H_
#define SOPHGO_MMC_CLOCK_LIB_H_

#include <Uefi.h>

EFI_STATUS
SophgoMmcEnableClock (
  IN  CONST VOID  *Fdt,
  IN  BOOLEAN     Embedded,
  OUT UINT32      *BaseClockMHz
  );

#endif
