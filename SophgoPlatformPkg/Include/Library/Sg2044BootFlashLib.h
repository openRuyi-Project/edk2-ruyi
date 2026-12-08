/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <Library/Sg2042SpiNorLib.h>

#define SG2044_TABLE        0x80000U
#define SG2044_ENTRY_BYTES  56U
#define SG2044_FSBL         (SG2044_TABLE + SIZE_4KB)
#define SG2044_VARIABLES    0xe00000U
#define SG2044_STORE_BYTES  (3 * SIZE_64KB)
#define SG2044_COREBOOT     SIZE_16MB

EFI_STATUS Sg2044ReserveBootFlash (VOID *Fdt);
EFI_STATUS Sg2044OpenBootFlash (CONST VOID *Fdt, SG2042_SPI_NOR *Nor);
EFI_STATUS Sg2044FindVariableStore (CONST UINT8 *Table, UINT32 *Start);
