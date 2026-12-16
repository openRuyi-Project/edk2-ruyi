/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <Uefi.h>
#include <IndustryStandard/SmBios.h>

extern CONST CHAR8 mCpuName[];
extern CONST UINT16 mMemoryDevices;
UINT64 CpuClock (CONST VOID *Fdt);
EFI_STATUS MemoryDevice (BOOLEAN Pisces, UINTN Slot, UINT64 Total, UINT64 *MiB, SMBIOS_TABLE_TYPE17 *Memory,
                         CHAR8 *Locator, UINTN Size);
