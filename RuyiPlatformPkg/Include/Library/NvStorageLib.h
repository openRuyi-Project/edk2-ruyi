/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <Library/NvFvbLib.h>

typedef VOID (*NV_FLASH_VIRTUAL_CHANGE)(VOID);

// Call from a runtime driver after reserving the flash controller for UEFI.
// Flash callbacks and Context must remain valid at runtime. Pass NULL for
// ConvertFlash when the backend keeps no private runtime pointers.
EFI_STATUS
NvStorageInstall (
  CONST NV_FLASH_OPS       *Flash,
  UINT32                   FlashOffset,
  NV_FLASH_VIRTUAL_CHANGE   ConvertFlash
  );

// Install a store with the supplied media layout. Preserve an unrecognized
// non-erased volume when ReformatInvalid is FALSE. Set BootOnlyWrites when
// the OS takes ownership of the flash controller after ExitBootServices.
EFI_STATUS
NvStorageInstallLayout (
  CONST NV_FLASH_OPS       *Flash,
  UINT32                   FlashOffset,
  NV_FLASH_VIRTUAL_CHANGE  ConvertFlash,
  CONST NV_FVB_LAYOUT      *Layout,
  BOOLEAN                  ReformatInvalid,
  BOOLEAN                  BootOnlyWrites
  );
