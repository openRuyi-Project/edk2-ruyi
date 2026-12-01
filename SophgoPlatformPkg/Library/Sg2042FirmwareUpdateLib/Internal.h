/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <Library/PlatformFirmwareUpdateLib.h>
#include <Library/Sg2042SpiNorLib.h>

#define CBFS_OFFSET    0x21000U
#define SCP_ENTRY_SIZE 56U

typedef struct {
  UINT32 Base;
  UINT32 Bytes;
  UINT32 ImageOffset;
} SOPHGO_FLASH_REGION;

BOOLEAN EntryMatches (CONST UINT8 *Entry, CONST CHAR8 *Name, UINT32 Offset, UINT32 Size, UINT64 LoadAddress);
EFI_STATUS ValidateRomMap (CONST UINT8 *Rom);
EFI_STATUS ProgramRegions (SG2042_SPI_NOR *Nor, CONST UINT8 *Image, CONST SOPHGO_FLASH_REGION *Regions,
                           UINTN Count, FIRMWARE_UPDATE_PROGRESS Progress, VOID *Context);
