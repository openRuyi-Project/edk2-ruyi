/** @file
  ASPEED AST2500 and AST2600 display controller programming.

  The register sequences, mode timings and pixel clock parameters follow
  the Linux ast DRM driver (drivers/gpu/drm/ast), which carries this notice:

    Copyright 2012 Red Hat Inc.
    Parts based on xf86-video-ast
    Copyright (c) 2005 ASPEED Technology Inc.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the
    "Software"), to deal in the Software without restriction, including
    without limitation the rights to use, copy, modify, merge, publish,
    distribute, sub license, and/or sell copies of the Software, and to
    permit persons to whom the Software is furnished to do so, subject to
    the following conditions:

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. IN NO EVENT SHALL
    THE COPYRIGHT HOLDERS, AUTHORS AND/OR ITS SUPPLIERS BE LIABLE FOR ANY CLAIM,
    DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
    OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
    USE OR OTHER DEALINGS IN THE SOFTWARE.

    The above copyright notice and this permission notice (including the
    next paragraph) shall be included in all copies or substantial portions
    of the Software.

  SPDX-License-Identifier: MIT
**/
#include <Library/DebugLib.h>
#include "Ast.h"

// Legacy VGA ports 0x3B0-0x3DF appear at offset 0x380 of the register BAR.
#define AST_IO_BASE  0x380
#define AST_ARI      0x40   // 0x3C0 attribute index and data write
#define AST_MR_W     0x42   // 0x3C2 miscellaneous output write
#define AST_ER       0x43   // 0x3C3 VGA enable
#define AST_SRI      0x44   // 0x3C4 sequencer index
#define AST_DWR      0x48   // 0x3C8 palette write index
#define AST_PDR      0x49   // 0x3C9 palette data
#define AST_MR_R     0x4C   // 0x3CC miscellaneous output read
#define AST_GRI      0x4E   // 0x3CE graphics controller index
#define AST_CRI      0x54   // 0x3D4 CRTC index
#define AST_IR1      0x5A   // 0x3DA input status 1

#define SYNC_NH   BIT0
#define SYNC_NV   BIT1
#define BORDER    BIT2

typedef struct {
  UINT32    Width;
  UINT32    Height;
  UINT16    HTotal;
  UINT16    HFrontPorch;
  UINT16    HSync;
  UINT16    VTotal;
  UINT16    VFrontPorch;
  UINT16    VSync;
  UINT8     Flags;
  UINT8     RefreshIndex;
  UINT8     ModeId;
  UINT8     DpIndex;
  UINT8     Pll[3];
} AST_MODE;

// 60 Hz entries of the VBIOS mode table with the AST2500 pixel clock table.
// DpIndex selects the matching video format of the AST2600 DisplayPort MCU.
STATIC CONST AST_MODE  mModes[] = {
  { 1024, 768,  1344, 24, 136, 806,  3, 6, SYNC_NH | SYNC_NV,          1, 0x31, 0x09, { 0x80, 0x64, 0x00 } },
  { 800,  600,  1056, 40, 128, 628,  1, 4, 0,                          2, 0x30, 0x05, { 0xee, 0x67, 0x01 } },
  { 640,  480,  800,  8,  96,  525,  2, 2, SYNC_NH | SYNC_NV | BORDER, 1, 0x2e, 0x00, { 0x2c, 0xe7, 0x03 } },
  { 1280, 1024, 1688, 48, 112, 1066, 1, 3, 0,                          1, 0x32, 0x0d, { 0x8e, 0x62, 0x00 } },
};

// Standard VGA register values for 32 bpp modes.
STATIC CONST UINT8  mMisc  = 0x2f;
STATIC CONST UINT8  mSeq[] = { 0x01, 0x0f, 0x00, 0x0e };
STATIC CONST UINT8  mCrtc[] = {
  0x5f, 0x4f, 0x50, 0x82, 0x54, 0x80, 0x0b, 0x3e,
  0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0xea, 0x8c, 0xdf, 0x28, 0x40, 0xe7, 0x04, 0xa3,
  0xff
};
STATIC CONST UINT8  mAttr[] = {
  0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
  0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
  0x01, 0x00, 0x00, 0x00
};
STATIC CONST UINT8  mGraphics[] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x0f, 0xff };

STATIC
UINT8
In8 (
  AST_DEVICE  *Ast,
  UINT32      Reg
  )
{
  UINT8  Value = 0xff;

  Ast->PciIo->Mem.Read (Ast->PciIo, EfiPciIoWidthUint8, AST_REG_BAR, AST_IO_BASE + Reg, 1, &Value);
  return Value;
}

STATIC
VOID
Out8 (
  AST_DEVICE  *Ast,
  UINT32      Reg,
  UINT8       Value
  )
{
  Ast->PciIo->Mem.Write (Ast->PciIo, EfiPciIoWidthUint8, AST_REG_BAR, AST_IO_BASE + Reg, 1, &Value);
}

STATIC
UINT8
GetIndex (
  AST_DEVICE  *Ast,
  UINT32      Port,
  UINT8       Index
  )
{
  Out8 (Ast, Port, Index);
  return In8 (Ast, Port + 1);
}

STATIC
VOID
SetIndex (
  AST_DEVICE  *Ast,
  UINT32      Port,
  UINT8       Index,
  UINT8       Value
  )
{
  Out8 (Ast, Port, Index);
  Out8 (Ast, Port + 1, Value);
}

// Keep the bits in Preserve and replace the others with Value.
STATIC
VOID
SetIndexMask (
  AST_DEVICE  *Ast,
  UINT32      Port,
  UINT8       Index,
  UINT8       Preserve,
  UINT8       Value
  )
{
  UINT8  Old = GetIndex (Ast, Port, Index) & Preserve;

  SetIndex (Ast, Port, Index, Old | (Value & (UINT8) ~Preserve));
}

// Poll an extended CRTC register until (Value & Mask) == Expected, for up to Ms milliseconds.
STATIC
BOOLEAN
WaitIndex (
  AST_DEVICE  *Ast,
  UINT8       Index,
  UINT8       Mask,
  UINT8       Expected,
  UINTN       Ms
  )
{
  UINTN  Loop;

  for (Loop = 0; Loop <= Ms; Loop++) {
    if ((GetIndex (Ast, AST_CRI, Index) & Mask) == Expected) {
      return TRUE;
    }

    gBS->Stall (1000);
  }

  return FALSE;
}

UINTN
AstModeCount (
  VOID
  )
{
  return ARRAY_SIZE (mModes);
}

VOID
AstModeSize (
  UINTN   Mode,
  UINT32  *Width,
  UINT32  *Height
  )
{
  *Width  = mModes[Mode].Width;
  *Height = mModes[Mode].Height;
}

EFI_STATUS
AstInit (
  AST_DEVICE  *Ast
  )
{
  UINT8  Index;

  if (!(In8 (Ast, AST_ER) & BIT0)) {
    // The BMC has not enabled VGA. Enable it and set the default extended registers.
    Out8 (Ast, AST_ER, BIT0);
    Out8 (Ast, AST_MR_W, BIT0);
    SetIndex (Ast, AST_CRI, 0x80, 0xa8);
    for (Index = 0x81; Index <= 0x9f; Index++) {
      SetIndex (Ast, AST_CRI, Index, 0x00);
    }

    SetIndex (Ast, AST_CRI, 0xa0, 0x0f);
    SetIndex (Ast, AST_CRI, 0xa1, 0x04);
    SetIndex (Ast, AST_CRI, 0xa2, 0x1f);
    SetIndex (Ast, AST_CRI, 0x8c, 0x01);
    SetIndex (Ast, AST_CRI, 0xb7, 0x00);
  }

  // Unlock the extended registers and use MMIO instead of legacy VGA I/O decode.
  SetIndex (Ast, AST_CRI, 0x80, 0xa8);
  SetIndex (Ast, AST_CRI, 0xa1, BIT2 | BIT1);
  if (GetIndex (Ast, AST_CRI, 0x80) == 0xff) {
    return EFI_DEVICE_ERROR;
  }

  // The SoC firmware reports the display transmitter in CRD1[3:1].
  Ast->Dp = (Ast->Revision >= 0x50) && ((GetIndex (Ast, AST_CRI, 0xd1) & 0x0e) == 0x0e);
  if (Ast->Dp) {
    // Wait for the DisplayPort MCU firmware, then report EDID handling as done.
    if (!WaitIndex (Ast, 0xd1, BIT5, BIT5, 1000)) {
      DEBUG ((DEBUG_WARN, "%a: DisplayPort MCU is not running\n", __func__));
      Ast->Dp = FALSE;
    } else {
      SetIndexMask (Ast, AST_CRI, 0xe5, (UINT8) ~BIT0, BIT0);
    }
  }

  Ast->VramSize = SIZE_8MB << (GetIndex (Ast, AST_CRI, 0xaa) & 0x3);
  switch (GetIndex (Ast, AST_CRI, 0x99) & 0x3) {
    case 1: Ast->VramSize -= SIZE_1MB;
      break;
    case 2: Ast->VramSize -= SIZE_2MB;
      break;
    case 3: Ast->VramSize -= SIZE_4MB;
      break;
  }

  return EFI_SUCCESS;
}

STATIC
VOID
WaitForRetrace (
  AST_DEVICE  *Ast
  )
{
  UINTN  Loop;

  for (Loop = 0; Loop < 1000 && !(In8 (Ast, AST_IR1) & BIT3); Loop++) {
    gBS->Stall (50);
  }
}

STATIC
VOID
SetStandardRegisters (
  AST_DEVICE  *Ast
  )
{
  UINT8  Index;

  Out8 (Ast, AST_MR_W, mMisc);
  SetIndex (Ast, AST_SRI, 0x00, 0x03);
  SetIndexMask (Ast, AST_SRI, 0x01, 0x20, mSeq[0]);
  for (Index = 1; Index < 4; Index++) {
    SetIndex (Ast, AST_SRI, Index + 1, mSeq[Index]);
  }

  // Leave the start address and offset registers to the caller.
  SetIndexMask (Ast, AST_CRI, 0x11, 0x7f, 0x00);
  for (Index = 0; Index < 25; Index++) {
    if ((Index != 0x0c) && (Index != 0x0d) && (Index != 0x13)) {
      SetIndex (Ast, AST_CRI, Index, mCrtc[Index]);
    }
  }

  In8 (Ast, AST_IR1);
  for (Index = 0; Index < 20; Index++) {
    Out8 (Ast, AST_ARI, Index);
    Out8 (Ast, AST_ARI, mAttr[Index]);
  }

  Out8 (Ast, AST_ARI, 0x14);
  Out8 (Ast, AST_ARI, 0x00);
  In8 (Ast, AST_IR1);
  Out8 (Ast, AST_ARI, 0x20);

  for (Index = 0; Index < 9; Index++) {
    SetIndex (Ast, AST_GRI, Index, mGraphics[Index]);
  }
}

STATIC
VOID
SetTimings (
  AST_DEVICE      *Ast,
  CONST AST_MODE  *Mode
  )
{
  UINT32  Border = (Mode->Flags & BORDER) ? 8 : 0;
  UINT32  HBlankStart = Mode->Width + Border;
  UINT32  HBlankEnd = Mode->HTotal - Border;
  UINT32  HSyncStart = Mode->Width + Border + Mode->HFrontPorch;
  UINT32  HSyncEnd = HSyncStart + Mode->HSync;
  UINT32  VBlankStart = Mode->Height + Border;
  UINT32  VBlankEnd = Mode->VTotal - Border;
  UINT32  VSyncStart = Mode->Height + Border + Mode->VFrontPorch;
  UINT32  VSyncEnd = VSyncStart + Mode->VSync;
  UINT8   Cr05 = 0, Cr07 = 0, Cr09 = 0, CrAc = 0, CrAd = 0, CrAe = 0;
  UINT32  Value;

  SetIndexMask (Ast, AST_CRI, 0x11, 0x7f, 0x00);

  Value = (Mode->HTotal >> 3) - 5;
  CrAc |= (Value & 0x100) ? BIT0 : 0;
  SetIndex (Ast, AST_CRI, 0x00, (UINT8)Value);
  Value = (Mode->Width >> 3) - 1;
  CrAc |= (Value & 0x100) ? BIT2 : 0;
  SetIndex (Ast, AST_CRI, 0x01, (UINT8)Value);
  Value = (HBlankStart >> 3) - 1;
  CrAc |= (Value & 0x100) ? BIT4 : 0;
  SetIndex (Ast, AST_CRI, 0x02, (UINT8)Value);
  Value = ((HBlankEnd >> 3) - 1) & 0x7f;
  Cr05 |= (Value & 0x20) ? BIT7 : 0;
  CrAd |= (Value & 0x40) ? BIT0 : 0;
  SetIndexMask (Ast, AST_CRI, 0x03, 0xe0, (UINT8)(Value & 0x1f));
  Value = (HSyncStart >> 3) - 1;
  CrAc |= (Value & 0x100) ? BIT6 : 0;
  SetIndex (Ast, AST_CRI, 0x04, (UINT8)Value);
  Value = ((HSyncEnd >> 3) - 1) & 0x3f;
  CrAd |= (Value & 0x20) ? BIT2 : 0;
  SetIndexMask (Ast, AST_CRI, 0x05, 0x60, (UINT8)((Value & 0x1f) | Cr05));
  SetIndex (Ast, AST_CRI, 0xac, CrAc);
  SetIndex (Ast, AST_CRI, 0xad, CrAd);
  SetIndexMask (Ast, AST_CRI, 0xfc, 0xfd, 0x00);

  Value = Mode->VTotal - 2;
  Cr07 |= ((Value & 0x100) ? BIT0 : 0) | ((Value & 0x200) ? BIT5 : 0);
  CrAe |= (Value & 0x400) ? BIT0 : 0;
  SetIndex (Ast, AST_CRI, 0x06, (UINT8)Value);
  Value = VSyncStart - 1;
  Cr07 |= ((Value & 0x100) ? BIT2 : 0) | ((Value & 0x200) ? BIT7 : 0);
  CrAe |= (Value & 0x400) ? BIT3 : 0;
  SetIndex (Ast, AST_CRI, 0x10, (UINT8)Value);
  Value = (VSyncEnd - 1) & 0x3f;
  CrAe |= ((Value & 0x10) ? BIT5 : 0) | ((Value & 0x20) ? BIT6 : 0);
  SetIndexMask (Ast, AST_CRI, 0x11, 0x70, (UINT8)(Value & 0xf));
  Value = Mode->Height - 1;
  Cr07 |= ((Value & 0x100) ? BIT1 : 0) | ((Value & 0x200) ? BIT6 : 0);
  CrAe |= (Value & 0x400) ? BIT1 : 0;
  SetIndex (Ast, AST_CRI, 0x12, (UINT8)Value);
  Value = VBlankStart - 1;
  Cr07 |= (Value & 0x100) ? BIT3 : 0;
  Cr09 |= (Value & 0x200) ? BIT5 : 0;
  CrAe |= (Value & 0x400) ? BIT2 : 0;
  SetIndex (Ast, AST_CRI, 0x15, (UINT8)Value);
  Value = VBlankEnd - 1;
  CrAe |= (Value & 0x100) ? BIT4 : 0;
  SetIndex (Ast, AST_CRI, 0x16, (UINT8)Value);

  SetIndex (Ast, AST_CRI, 0x07, Cr07);
  SetIndexMask (Ast, AST_CRI, 0x09, 0xdf, Cr09);
  SetIndex (Ast, AST_CRI, 0xae, CrAe | BIT7);
  SetIndexMask (Ast, AST_CRI, 0xb6, 0x3f, 0x00);
  SetIndexMask (Ast, AST_CRI, 0x11, 0x7f, 0x80);
}

EFI_STATUS
AstSetMode (
  AST_DEVICE  *Ast,
  UINTN       ModeNumber
  )
{
  CONST AST_MODE  *Mode;
  UINT32          Offset;
  UINT8           Misc;
  UINTN           Index;

  if (ModeNumber >= ARRAY_SIZE (mModes)) {
    return EFI_UNSUPPORTED;
  }

  Mode = &mModes[ModeNumber];
  if ((UINT64)Mode->Width * Mode->Height * 4 > Ast->VramSize) {
    return EFI_UNSUPPORTED;
  }

  if (Ast->Dp) {
    // Stop DisplayPort video while the CRTC changes.
    SetIndexMask (Ast, AST_CRI, 0xe3, (UINT8) ~BIT0, 0x00);
    WaitIndex (Ast, 0xdf, BIT4, 0x00, 1000);
  }

  WaitForRetrace (Ast);

  // Mode information for the BMC video capture.
  SetIndex (Ast, AST_CRI, 0x8d, Mode->RefreshIndex);
  SetIndex (Ast, AST_CRI, 0x8e, Mode->ModeId);
  SetIndex (Ast, AST_CRI, 0x91, 0x00);
  SetIndex (Ast, AST_CRI, 0xa1, BIT2 | BIT1);

  SetStandardRegisters (Ast);
  SetTimings (Ast, Mode);

  // Pixel clock.
  SetIndex (Ast, AST_CRI, 0xc0, Mode->Pll[0]);
  SetIndex (Ast, AST_CRI, 0xc1, Mode->Pll[1]);
  SetIndexMask (Ast, AST_CRI, 0xbb, 0x0f, (Mode->Pll[2] & 0xc0) | ((Mode->Pll[2] & 0x3) << 4));

  // Display memory request thresholds.
  if (Ast->Revision >= 0x50) {
    SetIndex (Ast, AST_CRI, 0xa7, 224);
    SetIndex (Ast, AST_CRI, 0xa6, 160);
  } else {
    SetIndex (Ast, AST_CRI, 0xa7, 120);
    SetIndex (Ast, AST_CRI, 0xa6, 96);
  }

  Misc = In8 (Ast, AST_MR_R) & (UINT8) ~0xc0;
  Misc |= (Mode->Flags & SYNC_NV) ? 0x80 : 0;
  Misc |= (Mode->Flags & SYNC_NH) ? 0x40 : 0;
  Out8 (Ast, AST_MR_W, Misc);

  // 32 bpp linear frame buffer with gamma correction.
  SetIndexMask (Ast, AST_CRI, 0xa0, 0x8f, BIT6 | BIT5 | BIT4);
  SetIndexMask (Ast, AST_CRI, 0xa3, 0xf0, BIT3);
  SetIndexMask (Ast, AST_CRI, 0xa8, 0xfd, BIT1);
  SetIndex (Ast, AST_CRI, 0x8c, 0x40);
  SetIndex (Ast, AST_CRI, 0x91, 0x00);

  // Identity gamma ramp.
  for (Index = 0; Index < 256; Index++) {
    Out8 (Ast, AST_DWR, (UINT8)Index);
    In8 (Ast, AST_SRI);
    Out8 (Ast, AST_PDR, (UINT8)Index);
    In8 (Ast, AST_SRI);
    Out8 (Ast, AST_PDR, (UINT8)Index);
    In8 (Ast, AST_SRI);
    Out8 (Ast, AST_PDR, (UINT8)Index);
    In8 (Ast, AST_SRI);
  }

  // Line pitch in units of 8 bytes and scan-out from the start of VRAM.
  Offset = (Mode->Width * 4) >> 3;
  SetIndex (Ast, AST_CRI, 0x13, (UINT8)Offset);
  SetIndex (Ast, AST_CRI, 0xb0, (UINT8)((Offset >> 8) & 0x3f));
  SetIndex (Ast, AST_CRI, 0x0d, 0x00);
  SetIndex (Ast, AST_CRI, 0x0c, 0x00);
  SetIndex (Ast, AST_CRI, 0xaf, 0x00);

  // Enable sync output and the screen.
  SetIndexMask (Ast, AST_CRI, 0x17, 0x7f, 0x80);
  SetIndexMask (Ast, AST_CRI, 0xb6, 0xfc, 0x00);
  SetIndexMask (Ast, AST_SRI, 0x01, (UINT8) ~0x20, 0x00);

  if (Ast->Dp) {
    // 24 bpp video in the DisplayPort format that matches the CRTC mode.
    SetIndex (Ast, AST_CRI, 0xe0, BIT5);
    SetIndex (Ast, AST_CRI, 0xe1, 0x00);
    SetIndex (Ast, AST_CRI, 0xe2, Mode->DpIndex);
    if (GetIndex (Ast, AST_CRI, 0xdf) & BIT0) {
      // A sink is present. Wake the PHY, wait for link training, then start video.
      SetIndexMask (Ast, AST_CRI, 0xe3, (UINT8) ~BIT4, 0x00);
      gBS->Stall (50 * 1000);
      if (!WaitIndex (Ast, 0xdc, BIT0, BIT0, 1000)) {
        DEBUG ((DEBUG_WARN, "%a: DisplayPort link training did not complete\n", __func__));
      }

      WaitForRetrace (Ast);
      SetIndexMask (Ast, AST_CRI, 0xe3, (UINT8) ~BIT0, BIT0);
      WaitIndex (Ast, 0xdf, BIT4, BIT4, 1000);
    }
  }

  return EFI_SUCCESS;
}
