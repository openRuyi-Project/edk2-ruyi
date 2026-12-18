/** SPDX-License-Identifier: BSD-2-Clause-Patent */

#ifndef SPACEMIT_K3_HARDWARE_LIB_H
#define SPACEMIT_K3_HARDWARE_LIB_H
#include <Uefi.h>

typedef struct {
  CONST CHAR8    *Compatible;
  CONST CHAR8    *ProductName;
  CONST CHAR8    *EepromProduct;
  CONST CHAR8    *DtbName;
  BOOLEAN        HasEc;
  BOOLEAN        FirmwareUsbA;
} K3_BOARD_INFO;

// Use the original tree handed to SEC even before FdtDxe publishes its copy.
CONST K3_BOARD_INFO *
K3GetBoardInfo (
  OUT CONST VOID  **Fdt OPTIONAL
  );

EFI_STATUS
K3FdtRegister (
  CONST VOID  *Fdt,
  INT32       Node,
  UINTN       Index,
  UINTN       Minimum,
  UINTN       *Base,
  UINTN       *Bytes
  );

EFI_STATUS
K3MapMmio (
  UINTN  Base,
  UINTN  Bytes
  );

EFI_STATUS
K3ApplyPins (
  CONST VOID  *Fdt,
  INT32       Consumer
  );

BOOLEAN
K3FdtEnabled (
  CONST VOID  *Fdt,
  INT32       Node
  );

typedef struct {
  UINTN      Base, Pad, Apbc;
  UINT32     Mask;
  BOOLEAN    ActiveLow;
} K3_GPIO;

// Without Enable the supply must already be on.
EFI_STATUS
K3ParseFixedSupply (
  CONST VOID   *Fdt,
  INT32        Consumer,
  CONST CHAR8  *Property,
  UINT32       Microvolts,
  K3_GPIO      *Enable OPTIONAL
  );

EFI_STATUS
K3ParseGpio (
  CONST VOID   *Fdt,
  INT32        Consumer,
  CONST CHAR8  *Property,
  K3_GPIO      *Gpio
  );

EFI_STATUS
K3GpioOutput (
  CONST K3_GPIO  *Gpio,
  BOOLEAN        Active
  );

#endif
