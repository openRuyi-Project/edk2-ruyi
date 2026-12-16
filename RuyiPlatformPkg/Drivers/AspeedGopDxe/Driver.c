/** @file
  Graphics output for the ASPEED AST2500 and AST2600 BMC display.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <IndustryStandard/Acpi.h>
#include <IndustryStandard/Pci.h>
#include <Library/BaseMemoryLib.h>
#include <Library/CpuMmioAddressLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiLib.h>
#include <Protocol/DriverBinding.h>
#include "Ast.h"

#define ASPEED_VENDOR_ID  0x1a03
#define ASPEED_VGA_ID     0x2000
#define MAX_DEVICES       4

STATIC AST_DEVICE  *mDevices[MAX_DEVICES];

STATIC
AST_DEVICE *
FindDevice (
  EFI_HANDLE  Controller
  )
{
  UINTN  Index;

  for (Index = 0; Index < MAX_DEVICES; Index++) {
    if ((mDevices[Index] != NULL) && (mDevices[Index]->Controller == Controller)) {
      return mDevices[Index];
    }
  }

  return NULL;
}

STATIC
EFI_STATUS
EFIAPI
QueryMode (
  EFI_GRAPHICS_OUTPUT_PROTOCOL          *This,
  UINT32                                ModeNumber,
  UINTN                                 *SizeOfInfo,
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  **Info
  )
{
  AST_DEVICE                            *Ast = BASE_CR (This, AST_DEVICE, Gop);
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION  *Mode;

  if ((SizeOfInfo == NULL) || (Info == NULL) || (ModeNumber >= This->Mode->MaxMode)) {
    return EFI_INVALID_PARAMETER;
  }

  Mode = AllocateZeroPool (sizeof (*Mode));
  if (Mode == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  AstModeSize (ModeNumber, &Mode->HorizontalResolution, &Mode->VerticalResolution);
  Mode->PixelFormat       = Ast->Info.PixelFormat;
  Mode->PixelsPerScanLine = Mode->HorizontalResolution;
  *SizeOfInfo             = sizeof (*Mode);
  *Info                   = Mode;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
SetMode (
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *This,
  UINT32                        ModeNumber
  )
{
  AST_DEVICE                           *Ast = BASE_CR (This, AST_DEVICE, Gop);
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL        Black;
  EFI_GRAPHICS_OUTPUT_MODE_INFORMATION BltInfo;
  EFI_STATUS                           Status;
  UINTN                                Size;

  if (ModeNumber >= This->Mode->MaxMode) {
    return EFI_UNSUPPORTED;
  }

  Status = AstSetMode (Ast, ModeNumber);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  AstModeSize (ModeNumber, &Ast->Info.HorizontalResolution, &Ast->Info.VerticalResolution);
  Ast->Info.PixelsPerScanLine = Ast->Info.HorizontalResolution;
  Ast->Mode.Mode              = ModeNumber;
  Ast->Mode.FrameBufferSize   = (Ast->Info.PixelFormat == PixelBltOnly) ? 0 :
                                (UINTN)Ast->Info.HorizontalResolution * Ast->Info.VerticalResolution * 4;
  BltInfo                     = Ast->Info;
  BltInfo.PixelFormat         = PixelBlueGreenRedReserved8BitPerColor;

  Size   = Ast->BltSize;
  Status = FrameBufferBltConfigure ((VOID *)(UINTN)Ast->FrameBuffer, &BltInfo, Ast->Blt, &Size);
  if (Status == RETURN_BUFFER_TOO_SMALL) {
    if (Ast->Blt != NULL) {
      FreePool (Ast->Blt);
    }

    Ast->Blt = AllocatePool (Size);
    if (Ast->Blt == NULL) {
      Ast->BltSize = 0;
      return EFI_OUT_OF_RESOURCES;
    }

    Ast->BltSize = Size;
    Status       = FrameBufferBltConfigure ((VOID *)(UINTN)Ast->FrameBuffer, &BltInfo, Ast->Blt, &Size);
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }

  ZeroMem (&Black, sizeof (Black));
  return FrameBufferBlt (
           Ast->Blt,
           &Black,
           EfiBltVideoFill,
           0,
           0,
           0,
           0,
           Ast->Info.HorizontalResolution,
           Ast->Info.VerticalResolution,
           0
           );
}

STATIC
EFI_STATUS
EFIAPI
Blt (
  EFI_GRAPHICS_OUTPUT_PROTOCOL       *This,
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL      *BltBuffer,
  EFI_GRAPHICS_OUTPUT_BLT_OPERATION  BltOperation,
  UINTN                              SourceX,
  UINTN                              SourceY,
  UINTN                              DestinationX,
  UINTN                              DestinationY,
  UINTN                              Width,
  UINTN                              Height,
  UINTN                              Delta
  )
{
  AST_DEVICE  *Ast = BASE_CR (This, AST_DEVICE, Gop);
  EFI_TPL     Tpl;
  EFI_STATUS  Status;

  if (Ast->Blt == NULL) {
    return EFI_NOT_READY;
  }

  Tpl    = gBS->RaiseTPL (TPL_NOTIFY);
  Status = FrameBufferBlt (Ast->Blt, BltBuffer, BltOperation, SourceX, SourceY, DestinationX, DestinationY, Width, Height, Delta);
  gBS->RestoreTPL (Tpl);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Supported (
  EFI_DRIVER_BINDING_PROTOCOL  *This,
  EFI_HANDLE                   Controller,
  EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  EFI_PCI_IO_PROTOCOL  *PciIo;
  PCI_TYPE00           Pci;
  EFI_STATUS           Status;

  Status = gBS->OpenProtocol (Controller, &gEfiPciIoProtocolGuid, (VOID **)&PciIo, This->DriverBindingHandle, Controller, EFI_OPEN_PROTOCOL_BY_DRIVER);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = PciIo->Pci.Read (PciIo, EfiPciIoWidthUint32, 0, sizeof (Pci) / sizeof (UINT32), &Pci);
  if (!EFI_ERROR (Status) &&
      ((Pci.Hdr.VendorId != ASPEED_VENDOR_ID) || (Pci.Hdr.DeviceId != ASPEED_VGA_ID) ||
       (Pci.Hdr.ClassCode[2] != PCI_CLASS_DISPLAY) || (Pci.Hdr.RevisionID < 0x40)))
  {
    // AST2500 (revision 0x40) and later expose the VGA registers through MMIO.
    Status = EFI_UNSUPPORTED;
  }

  gBS->CloseProtocol (Controller, &gEfiPciIoProtocolGuid, This->DriverBindingHandle, Controller);
  return Status;
}

// The frame buffer address as seen by the CPU.
STATIC
EFI_STATUS
GetFrameBuffer (
  AST_DEVICE  *Ast
  )
{
  EFI_ACPI_ADDRESS_SPACE_DESCRIPTOR  *Bar;
  EFI_STATUS                         Status;

  Status = Ast->PciIo->GetBarAttributes (Ast->PciIo, AST_VRAM_BAR, NULL, (VOID **)&Bar);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if ((Bar->Desc != ACPI_ADDRESS_SPACE_DESCRIPTOR) || (Bar->ResType != ACPI_ADDRESS_SPACE_TYPE_MEM) ||
      (Bar->AddrLen < Ast->VramSize) || (Bar->AddrRangeMin > MAX_UINTN - (Ast->VramSize - 1)))
  {
    Status = EFI_UNSUPPORTED;
  } else {
    // GetBarAttributes returns the host physical address. Keep a private
    // CPU alias for BLT when the physical address cannot be dereferenced.
    Ast->FrameBuffer = CpuMmioAddress ((UINTN)Bar->AddrRangeMin);
    if (Ast->FrameBuffer == Bar->AddrRangeMin) {
      Ast->Info.PixelFormat     = PixelBlueGreenRedReserved8BitPerColor;
      Ast->Mode.FrameBufferBase = Bar->AddrRangeMin;
    } else {
      Ast->Info.PixelFormat = PixelBltOnly;
    }
  }

  FreePool (Bar);
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
Start (
  EFI_DRIVER_BINDING_PROTOCOL  *This,
  EFI_HANDLE                   Controller,
  EFI_DEVICE_PATH_PROTOCOL     *RemainingDevicePath
  )
{
  ACPI_ADR_DEVICE_PATH      Node;
  EFI_DEVICE_PATH_PROTOCOL  *Parent;
  AST_DEVICE                *Ast;
  UINT64                    Supports;
  UINTN                     Slot;
  EFI_STATUS                Status;
  BOOLEAN                   Enabled = FALSE;

  for (Slot = 0; Slot < MAX_DEVICES && mDevices[Slot] != NULL; Slot++) {
  }

  if (Slot == MAX_DEVICES) {
    return EFI_OUT_OF_RESOURCES;
  }

  Ast = AllocateZeroPool (sizeof (*Ast));
  if (Ast == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Ast->Controller = Controller;
  Status          = gBS->OpenProtocol (Controller, &gEfiPciIoProtocolGuid, (VOID **)&Ast->PciIo, This->DriverBindingHandle, Controller, EFI_OPEN_PROTOCOL_BY_DRIVER);
  if (EFI_ERROR (Status)) {
    FreePool (Ast);
    return Status;
  }

  Status = gBS->OpenProtocol (Controller, &gEfiDevicePathProtocolGuid, (VOID **)&Parent, This->DriverBindingHandle, Controller, EFI_OPEN_PROTOCOL_GET_PROTOCOL);
  if (!EFI_ERROR (Status)) {
    Status = Ast->PciIo->Pci.Read (Ast->PciIo, EfiPciIoWidthUint8, PCI_REVISION_ID_OFFSET, 1, &Ast->Revision);
  }

  if (!EFI_ERROR (Status)) {
    Status = Ast->PciIo->Attributes (Ast->PciIo, EfiPciIoAttributeOperationGet, 0, &Ast->OriginalAttributes);
  }

  if (!EFI_ERROR (Status)) {
    Status = Ast->PciIo->Attributes (Ast->PciIo, EfiPciIoAttributeOperationSupported, 0, &Supports);
  }

  if (!EFI_ERROR (Status)) {
    Status  = Ast->PciIo->Attributes (Ast->PciIo, EfiPciIoAttributeOperationEnable, Supports & EFI_PCI_IO_ATTRIBUTE_MEMORY, NULL);
    Enabled = !EFI_ERROR (Status);
  }

  if (!EFI_ERROR (Status)) {
    Status = AstInit (Ast);
  }

  if (!EFI_ERROR (Status)) {
    Status = GetFrameBuffer (Ast);
  }

  if (!EFI_ERROR (Status)) {
    ZeroMem (&Node, sizeof (Node));
    Node.Header.Type    = ACPI_DEVICE_PATH;
    Node.Header.SubType = ACPI_ADR_DP;
    Node.ADR            = ACPI_DISPLAY_ADR (1, 0, 0, 1, 0, ACPI_ADR_DISPLAY_TYPE_VGA, 0, 0);
    SetDevicePathNodeLength (&Node.Header, sizeof (Node));
    Ast->DevicePath = AppendDevicePathNode (Parent, &Node.Header);
    Status          = Ast->DevicePath == NULL ? EFI_OUT_OF_RESOURCES : EFI_SUCCESS;
  }

  if (!EFI_ERROR (Status)) {
    Ast->Gop.QueryMode = QueryMode;
    Ast->Gop.SetMode   = SetMode;
    Ast->Gop.Blt       = Blt;
    Ast->Gop.Mode      = &Ast->Mode;
    Ast->Mode.MaxMode  = (UINT32)AstModeCount ();
    Ast->Mode.Info     = &Ast->Info;
    Ast->Mode.SizeOfInfo = sizeof (Ast->Info);
    Status             = SetMode (&Ast->Gop, 0);
  }

  if (!EFI_ERROR (Status)) {
    Status = gBS->InstallMultipleProtocolInterfaces (
                    &Ast->Child,
                    &gEfiDevicePathProtocolGuid,
                    Ast->DevicePath,
                    &gEfiGraphicsOutputProtocolGuid,
                    &Ast->Gop,
                    NULL
                    );
  }

  if (!EFI_ERROR (Status)) {
    EFI_PCI_IO_PROTOCOL  *ChildPciIo;

    Status = gBS->OpenProtocol (Controller, &gEfiPciIoProtocolGuid, (VOID **)&ChildPciIo, This->DriverBindingHandle, Ast->Child, EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER);
    if (EFI_ERROR (Status)) {
      gBS->UninstallMultipleProtocolInterfaces (Ast->Child, &gEfiDevicePathProtocolGuid, Ast->DevicePath, &gEfiGraphicsOutputProtocolGuid, &Ast->Gop, NULL);
    }
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "%a: %r\n", __func__, Status));
    if (Enabled) {
      Ast->PciIo->Attributes (Ast->PciIo, EfiPciIoAttributeOperationSet, Ast->OriginalAttributes, NULL);
    }

    gBS->CloseProtocol (Controller, &gEfiPciIoProtocolGuid, This->DriverBindingHandle, Controller);
    if (Ast->DevicePath != NULL) {
      FreePool (Ast->DevicePath);
    }

    if (Ast->Blt != NULL) {
      FreePool (Ast->Blt);
    }

    FreePool (Ast);
    return Status;
  }

  mDevices[Slot] = Ast;
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
Stop (
  EFI_DRIVER_BINDING_PROTOCOL  *This,
  EFI_HANDLE                   Controller,
  UINTN                        NumberOfChildren,
  EFI_HANDLE                   *ChildHandleBuffer
  )
{
  AST_DEVICE  *Ast = FindDevice (Controller);
  EFI_STATUS  Status;
  UINTN       Index;

  if (Ast == NULL) {
    return EFI_DEVICE_ERROR;
  }

  if (NumberOfChildren != 0) {
    gBS->CloseProtocol (Controller, &gEfiPciIoProtocolGuid, This->DriverBindingHandle, Ast->Child);
    Status = gBS->UninstallMultipleProtocolInterfaces (Ast->Child, &gEfiDevicePathProtocolGuid, Ast->DevicePath, &gEfiGraphicsOutputProtocolGuid, &Ast->Gop, NULL);
    if (EFI_ERROR (Status)) {
      EFI_PCI_IO_PROTOCOL  *ChildPciIo;

      gBS->OpenProtocol (Controller, &gEfiPciIoProtocolGuid, (VOID **)&ChildPciIo, This->DriverBindingHandle, Ast->Child, EFI_OPEN_PROTOCOL_BY_CHILD_CONTROLLER);
      return Status;
    }

    Ast->Child = NULL;
    return EFI_SUCCESS;
  }

  Ast->PciIo->Attributes (Ast->PciIo, EfiPciIoAttributeOperationSet, Ast->OriginalAttributes, NULL);
  gBS->CloseProtocol (Controller, &gEfiPciIoProtocolGuid, This->DriverBindingHandle, Controller);
  for (Index = 0; Index < MAX_DEVICES; Index++) {
    if (mDevices[Index] == Ast) {
      mDevices[Index] = NULL;
    }
  }

  FreePool (Ast->DevicePath);
  if (Ast->Blt != NULL) {
    FreePool (Ast->Blt);
  }

  FreePool (Ast);
  return EFI_SUCCESS;
}

STATIC EFI_DRIVER_BINDING_PROTOCOL  mBinding = {
  Supported, Start, Stop, 0x10, NULL, NULL
};

EFI_STATUS
EFIAPI
AspeedGopEntry (
  EFI_HANDLE        ImageHandle,
  EFI_SYSTEM_TABLE  *SystemTable
  )
{
  return EfiLibInstallDriverBinding (ImageHandle, SystemTable, &mBinding, ImageHandle);
}
