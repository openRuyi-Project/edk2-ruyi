/** @file
  ASPEED AST2500 and AST2600 graphics output driver.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#pragma once

#include <Uefi.h>
#include <Protocol/DevicePath.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/PciIo.h>
#include <Library/FrameBufferBltLib.h>
#include <Library/UefiBootServicesTableLib.h>

#define AST_VRAM_BAR  0
#define AST_REG_BAR   1

typedef struct {
  EFI_HANDLE                              Controller;
  EFI_HANDLE                              Child;
  EFI_PCI_IO_PROTOCOL                     *PciIo;
  UINT64                                  OriginalAttributes;
  EFI_DEVICE_PATH_PROTOCOL                *DevicePath;
  EFI_GRAPHICS_OUTPUT_PROTOCOL            Gop;
  EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE       Mode;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION    Info;
  FRAME_BUFFER_CONFIGURE                  *Blt;
  UINTN                                   BltSize;
  UINT64                                  FrameBuffer;
  UINT32                                  VramSize;
  UINT8                                   Revision;
  BOOLEAN                                 Dp;
} AST_DEVICE;

EFI_STATUS
AstInit (
  AST_DEVICE  *Ast
  );

UINTN
AstModeCount (
  VOID
  );

VOID
AstModeSize (
  UINTN   Mode,
  UINT32  *Width,
  UINT32  *Height
  );

EFI_STATUS
AstSetMode (
  AST_DEVICE  *Ast,
  UINTN       Mode
  );
