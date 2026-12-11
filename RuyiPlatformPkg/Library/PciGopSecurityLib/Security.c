/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/PciGopPolicyLib.h>
#include <IndustryStandard/PeImage.h>
#include <Protocol/PciIo.h>
#include <Library/DebugLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BaseLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/PeCoffImageEmulator.h>
#include <Library/DevicePathLib.h>
#include <Library/SecurityManagementLib.h>
#include <Library/UefiBootServicesTableLib.h>

typedef struct {
  LIST_ENTRY                Link;
  UINTN                     Size;
  EFI_DEVICE_PATH_PROTOCOL  Path;
} DEFERRED_GOP;

STATIC LIST_ENTRY mDeferred = INITIALIZE_LIST_HEAD_VARIABLE (mDeferred);

STATIC VOID
RememberPciGop (CONST EFI_DEVICE_PATH_PROTOCOL *Path)
{
  UINTN Size = GetDevicePathSize (Path);
  DEFERRED_GOP *Item;

  for (LIST_ENTRY *Link = GetFirstNode (&mDeferred); !IsNull (&mDeferred, Link); Link = GetNextNode (&mDeferred, Link)) {
    Item = BASE_CR (Link, DEFERRED_GOP, Link);
    if ((Item->Size == Size) && (CompareMem (&Item->Path, Path, Size) == 0)) {
      return;
    }
  }

  Item = AllocatePool (OFFSET_OF (DEFERRED_GOP, Path) + Size);
  if (Item != NULL) {
    Item->Size = Size;
    CopyMem (&Item->Path, Path, Size);
    InsertTailList (&mDeferred, &Item->Link);
  }
}

STATIC VOID EFIAPI
DispatchDeferredPciGop (VOID)
{
  EFI_STATUS Status;
  EFI_HANDLE *Handles;
  UINTN Count;
  BOOLEAN X64 = FALSE;
  VOID *Ready;

  if (IsListEmpty (&mDeferred) || EFI_ERROR (gBS->LocateProtocol (&gPciGopPolicyReadyGuid, NULL, &Ready))) {
    return;
  }
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEdkiiPeCoffImageEmulatorProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return;
  }
  for (UINTN Index = 0; Index < Count; Index++) {
    EDKII_PECOFF_IMAGE_EMULATOR_PROTOCOL *Emulator;
    if (!EFI_ERROR (gBS->HandleProtocol (Handles[Index], &gEdkiiPeCoffImageEmulatorProtocolGuid, (VOID **)&Emulator)) &&
        (Emulator->MachineType == EFI_IMAGE_MACHINE_X64)) {
      X64 = TRUE;
      break;
    }
  }
  FreePool (Handles);
  if (!X64) {
    return;
  }
  while (!IsListEmpty (&mDeferred)) {
    DEFERRED_GOP *Item = BASE_CR (GetFirstNode (&mDeferred), DEFERRED_GOP, Link);
    EFI_HANDLE Image = NULL;

    RemoveEntryList (&Item->Link);
    // Re-read the image through the controller's LoadFile2 path and authenticate it again.
    Status = gBS->LoadImage (FALSE, gImageHandle, &Item->Path, NULL, 0, &Image);
    if (!EFI_ERROR (Status)) {
      Status = gBS->StartImage (Image, NULL, NULL);
    } else if ((Status == EFI_SECURITY_VIOLATION) && (Image != NULL)) {
      gBS->UnloadImage (Image);
    }
    DEBUG ((DEBUG_INFO, "Deferred PCI graphics ROM: %r\n", Status));
    FreePool (Item);
  }
}

STATIC EFI_STATUS EFIAPI
CheckImage (
  UINT32                          AuthenticationStatus,
  CONST EFI_DEVICE_PATH_PROTOCOL  *File,
  VOID                            *FileBuffer,
  UINTN                           FileSize,
  BOOLEAN                         BootPolicy
  )
{
  UINT16                          Machine;
  PCI_GOP_POLICY                  Policy;
  CONST EFI_DEVICE_PATH_PROTOCOL  *Node;
  EFI_DEVICE_PATH_PROTOCOL        *Remaining;
  EFI_HANDLE                      Controller;
  PCI_TYPE00                      Pci;
  EFI_STATUS                      Status;
  VOID                            *Ready;

  if ((File == NULL) || (FileBuffer == NULL)) {
    return EFI_SUCCESS;
  }

  Policy = PciGopFilePolicy (File);
  if (Policy != PciGopX64) {
    if (EFI_ERROR (gBS->LocateProtocol (&gPciGopPolicyReadyGuid, NULL, &Ready))) {
      return EFI_ACCESS_DENIED;
    }

    return PciGopVerifyImage (Policy, FileBuffer, FileSize) ?
           EFI_SUCCESS : EFI_ACCESS_DENIED;
  }

  if (!IsDevicePathValid (File, 0)) {
    return EFI_ACCESS_DENIED;
  }

  for (Node = File; !IsDevicePathEnd (Node); Node = NextDevicePathNode (Node)) {
    if ((DevicePathType (Node) == MEDIA_DEVICE_PATH) &&
        (DevicePathSubType (Node) == MEDIA_RELATIVE_OFFSET_RANGE_DP) &&
        IsDevicePathEnd (NextDevicePathNode (Node)))
    {
      break;
    }
  }

  if (IsDevicePathEnd (Node)) {
    return EFI_SUCCESS;
  }

  if (DevicePathNodeLength (Node) != sizeof (MEDIA_RELATIVE_OFFSET_RANGE_DEVICE_PATH)) {
    return EFI_ACCESS_DENIED;
  }

  Machine = PciGopImageMachine (FileBuffer, FileSize);
  if (Machine == EFI_IMAGE_MACHINE_RISCV64) {
    return EFI_SUCCESS;
  }

  // Non-native onboard ROMs default to x64; AMD GCN uses a pinned replacement.
  if (Machine != EFI_IMAGE_MACHINE_X64) {
    return EFI_ACCESS_DENIED;
  }

  Remaining = (EFI_DEVICE_PATH_PROTOCOL *)File;
  Status    = gBS->LocateDevicePath (&gEfiPciIoProtocolGuid, &Remaining, &Controller);
  if (EFI_ERROR (Status) || (Remaining != Node) || EFI_ERROR (PciGopReadPciDevice (Controller, &Pci))) {
    return EFI_ACCESS_DENIED;
  }

  if ((Pci.Hdr.ClassCode[2] == PCI_CLASS_DISPLAY) &&
      (PciGopPolicyForDevice (Pci.Hdr.VendorId, Pci.Hdr.DeviceId) != PciGopX64))
  {
    DEBUG ((DEBUG_INFO, "PCI GOP: skip onboard image for %04x:%04x\n", Pci.Hdr.VendorId, Pci.Hdr.DeviceId));
    return EFI_ACCESS_DENIED;
  }

  if (EFI_ERROR (gBS->LocateProtocol (&gPciGopPolicyReadyGuid, NULL, &Ready))) {
    if (Pci.Hdr.ClassCode[2] == PCI_CLASS_DISPLAY) {
      RememberPciGop (File);
    }
    return EFI_ACCESS_DENIED;
  }

  return EFI_SUCCESS;
}

EFI_STATUS EFIAPI
PciGopSecurityConstructor (
  EFI_HANDLE        ImageHandle,
  EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS Status = RegisterSecurity2Handler (CheckImage, EFI_AUTH_OPERATION_VERIFY_IMAGE | EFI_AUTH_OPERATION_IMAGE_REQUIRED);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  return gBS->InstallProtocolInterface (&ImageHandle, &gRuyiDispatchDeferredPciGopProtocolGuid,
                                         EFI_NATIVE_INTERFACE, (VOID *)DispatchDeferredPciGop);
}
