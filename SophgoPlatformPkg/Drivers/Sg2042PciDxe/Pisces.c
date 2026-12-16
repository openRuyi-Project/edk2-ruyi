/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <IndustryStandard/Pci.h>
#include <IndustryStandard/PciExpress21.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/PciPlatform.h>

#define LINK_POLL_US    10000U
#define LINK_WAIT_US  5000000U

// Empty slots and both root bridges share one budget per enumeration.
STATIC UINT32 mPollsLeft;

STATIC EFI_STATUS EFIAPI
Notify (EFI_PCI_PLATFORM_PROTOCOL *This, EFI_HANDLE HostBridge,
        EFI_PCI_HOST_BRIDGE_RESOURCE_ALLOCATION_PHASE Phase, EFI_PCI_EXECUTION_PHASE When)
{
  if ((Phase == EfiPciHostBridgeBeginEnumeration) && (When == ChipsetEntry)) {
    mPollsLeft = LINK_WAIT_US / LINK_POLL_US;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Prepare (EFI_PCI_PLATFORM_PROTOCOL *This, EFI_HANDLE HostBridge, EFI_HANDLE RootBridge,
         EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL_PCI_ADDRESS Address,
         EFI_PCI_CONTROLLER_RESOURCE_ALLOCATION_PHASE Phase, EFI_PCI_EXECUTION_PHASE When)
{
  EFI_PCI_ROOT_BRIDGE_IO_PROTOCOL *Io;
  UINT64 Base;
  UINT32 Header;
  UINT8 Cap;
  BOOLEAN Waited = FALSE;

  if ((Phase != EfiPciBeforeChildBusEnumeration) || (When != ChipsetEntry) || !mPollsLeft) {
    return EFI_SUCCESS;
  }
  if (EFI_ERROR (gBS->HandleProtocol (RootBridge, &gEfiPciRootBridgeIoProtocolGuid, (VOID **)&Io))) {
    return EFI_NOT_FOUND;
  }
  Base = EFI_PCI_ADDRESS (Address.Bus, Address.Device, Address.Function, 0);
  if (EFI_ERROR (Io->Pci.Read (Io, EfiPciWidthUint32, Base + PCI_REVISION_ID_OFFSET, 1, &Header)) ||
      ((Header >> 16) != ((PCI_CLASS_BRIDGE << 8) | PCI_CLASS_BRIDGE_P2P)) ||
      EFI_ERROR (Io->Pci.Read (Io, EfiPciWidthUint8, Base + PCI_CAPABILITY_POINTER_OFFSET, 1, &Cap))) {
    return EFI_SUCCESS;
  }
  // A conventional capability is at least four bytes, starting at 0x40.
  for (UINTN Count = 0; (Count < 48) && (Cap >= 0x40) && !(Cap & 3); Count++) {
    if (EFI_ERROR (Io->Pci.Read (Io, EfiPciWidthUint32, Base + Cap, 1, &Header))) {
      break;
    }
    if ((UINT8)Header == PCI_EXPRESS_CAPABILITY_ID) {
      PCI_REG_PCIE_LINK_CAPABILITY LinkCap;
      PCI_REG_PCIE_LINK_STATUS Link;
      if ((((Header >> 20) & 15) != PCIE_DEVICE_PORT_TYPE_DOWNSTREAM_PORT) ||
          (Cap > 0x100 - OFFSET_OF (PCI_CAPABILITY_PCIEXP, LinkStatus) - sizeof (Link)) ||
          EFI_ERROR (Io->Pci.Read (Io, EfiPciWidthUint32,
                     Base + Cap + OFFSET_OF (PCI_CAPABILITY_PCIEXP, LinkCapability), 1, &LinkCap)) ||
          !LinkCap.Bits.DataLinkLayerLinkActive) {
        break;
      }
      while (!EFI_ERROR (Io->Pci.Read (Io, EfiPciWidthUint16,
                         Base + Cap + OFFSET_OF (PCI_CAPABILITY_PCIEXP, LinkStatus), 1, &Link))) {
        if (Link.Uint16 == MAX_UINT16) {
          break;
        }
        if (Link.Bits.DataLinkLayerLinkActive) {
          if (Waited) {
            // Allow configuration requests 100 ms after the link comes up.
            gBS->Stall (100000);
          }
          break;
        }
        if (mPollsLeft == 0) {
          break;
        }
        Waited = TRUE;
        --mPollsLeft;
        gBS->Stall (LINK_POLL_US);
      }
      break;
    }
    Cap = (UINT8)(Header >> 8);
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Policy (CONST EFI_PCI_PLATFORM_PROTOCOL *This, EFI_PCI_PLATFORM_POLICY *PciPolicy)
{
  return EFI_UNSUPPORTED;
}

STATIC EFI_STATUS EFIAPI
Rom (CONST EFI_PCI_PLATFORM_PROTOCOL *This, EFI_HANDLE Device, VOID **Image, UINTN *Size)
{
  return EFI_NOT_FOUND;
}

EFI_PCI_PLATFORM_PROTOCOL gPiscesPciPlatform = { Notify, Prepare, Policy, Rom };
