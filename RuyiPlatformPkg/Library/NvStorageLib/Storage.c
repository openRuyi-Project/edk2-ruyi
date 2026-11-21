/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Guid/EventGroup.h>
#include <Guid/NvVarStoreFormatted.h>
#include <Protocol/DevicePath.h>
#include <Protocol/FaultTolerantWrite.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/NvStorageLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/UefiRuntimeLib.h>

STATIC NV_FLASH_VIRTUAL_CHANGE mConvertFlash;
STATIC NV_FVB      mFvb;
STATIC NV_FVB_LAYOUT mLayout;
STATIC EFI_HANDLE  mHandle;
STATIC EFI_EVENT   mFtwEvent;
STATIC VOID        *mFtwRegistration;
STATIC struct {
  MEMMAP_DEVICE_PATH          Memory;
  EFI_DEVICE_PATH_PROTOCOL    End;
} mPath = {
  {
    { HARDWARE_DEVICE_PATH, HW_MEMMAP_DP,                   { sizeof (MEMMAP_DEVICE_PATH),       0 }
    },
    EfiRuntimeServicesData, 0, 0
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC VOID EFIAPI
VirtualAddressChange (
  EFI_EVENT  Event,
  VOID       *Context
  )
{
  if (mConvertFlash != NULL) { mConvertFlash (); }
  EfiConvertPointer (EFI_OPTIONAL_PTR, &mFvb.Flash.Context);
  EfiConvertPointer (0, (VOID **)&mFvb.Mirror);
  mFvb.Physical = (UINTN)mFvb.Mirror;
  EfiConvertPointer (0, (VOID **)&mFvb.Flash.Read);
  EfiConvertPointer (0, (VOID **)&mFvb.Flash.Program);
  EfiConvertPointer (0, (VOID **)&mFvb.Flash.Erase);
  EfiConvertPointer (0, (VOID **)&mFvb.Protocol.GetAttributes);
  EfiConvertPointer (0, (VOID **)&mFvb.Protocol.SetAttributes);
  EfiConvertPointer (0, (VOID **)&mFvb.Protocol.GetPhysicalAddress);
  EfiConvertPointer (0, (VOID **)&mFvb.Protocol.GetBlockSize);
  EfiConvertPointer (0, (VOID **)&mFvb.Protocol.Read);
  EfiConvertPointer (0, (VOID **)&mFvb.Protocol.Write);
  EfiConvertPointer (0, (VOID **)&mFvb.Protocol.EraseBlocks);
}

STATIC VOID EFIAPI
LockBootStore (EFI_EVENT Event, VOID *Context)
{
  mFvb.Attributes &= ~EFI_FVB2_WRITE_STATUS;
  mFvb.WriteLocked = TRUE;
}

STATIC VOID EFIAPI
FtwReady (
  EFI_EVENT  Event,
  VOID       *Context
  )
{
  EFI_FAULT_TOLERANT_WRITE_PROTOCOL  *Ftw;

  if (!mHandle || EFI_ERROR (
                    gBS->LocateProtocol (
                           &gEfiFaultTolerantWriteProtocolGuid,
                           NULL,
                           (VOID **)&Ftw
                           )
                    ))
  {
    return;
  }

  // FTW may have replayed an interrupted reclaim. Reload and validate that
  // result before allowing VariableRuntimeDxe to cache the variable store.
  NV_FLASH_OPS  Ops     = mFvb.Flash;
  VOID          *Mirror = mFvb.Mirror;
  EFI_STATUS    Status  = NvFvbInitializeLayout (&mFvb, Mirror, &Ops, mFvb.FlashOffset, &mLayout);

  if (EFI_ERROR (Status) && mLayout.VendorHeader) {
    // Recovery did not yield a valid primary. Leave NOR alone and allow BDS.
    LockBootStore (NULL, NULL);
    Status = PcdSetBoolS (PcdEmuVariableNvModeEnable, TRUE);
  }
  if (!EFI_ERROR (Status)) {
    Status = gBS->InstallProtocolInterface (
                    &mHandle,
                    &gEdkiiNvVarStoreFormattedGuid,
                    EFI_NATIVE_INTERFACE,
                    NULL
                    );
  }

  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "NV store is not ready after FTW recovery: %r\n", Status));
  }

  gBS->CloseEvent (Event);
  mFtwEvent = NULL;
}

EFI_STATUS
NvStorageInstallLayout (
  CONST NV_FLASH_OPS       *Flash,
  UINT32                   FlashOffset,
  NV_FLASH_VIRTUAL_CHANGE   ConvertFlash,
  CONST NV_FVB_LAYOUT       *Layout,
  BOOLEAN                   ReformatInvalid,
  BOOLEAN                   BootOnlyWrites
  )
{
  EFI_STATUS Status;
  EFI_EVENT VirtualEvent = NULL, ExitEvent = NULL;
  if (!Layout || !Layout->VariableSize || !Layout->WorkingSize || !Layout->SpareSize ||
      (Layout->WorkingSize & (Layout->WorkingSize - 1)) ||
      ((Layout->VariableSize | Layout->WorkingSize | Layout->SpareSize) % NV_BLOCK_SIZE)) {
    return EFI_INVALID_PARAMETER;
  }
  UINT64 TotalSize = (UINT64)Layout->VariableSize + Layout->WorkingSize + Layout->SpareSize;
  if (TotalSize > MAX_UINT32 || FlashOffset > MAX_UINT32 - TotalSize) { return EFI_INVALID_PARAMETER; }
  UINTN Pages = EFI_SIZE_TO_PAGES (TotalSize);

  if (!Flash || !Flash->Read || !Flash->Program || !Flash->Erase) {
    return EFI_INVALID_PARAMETER;
  }
  if (mHandle) { return EFI_ALREADY_STARTED; }
  mLayout = *Layout;
  mConvertFlash = ConvertFlash;

  VOID  *Mirror = AllocateAlignedRuntimePages (Pages, Layout->WorkingSize);

  if (!Mirror) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = NvFvbInitializeLayout (&mFvb, Mirror, Flash, FlashOffset, &mLayout);
  if ((Status == EFI_VOLUME_CORRUPTED) && !ReformatInvalid &&
      NvFvbHasPendingReclaim (&mFvb, &mLayout)) {
    // Publish the block interface now; FtwReady validates the repaired FV.
    Status = EFI_SUCCESS;
  }
  if (EFI_ERROR (Status) && (Status != EFI_VOLUME_CORRUPTED || !ReformatInvalid)) {
    DEBUG ((DEBUG_ERROR, "NV storage initialization failed: %r\n", Status));
    goto Error;
  }

  if (Status == EFI_VOLUME_CORRUPTED) {
    DEBUG ((DEBUG_WARN, "NV store header invalid; erasing and initializing\n"));
    for (UINT32 Offset = 0; Offset < TotalSize; Offset += NV_BLOCK_SIZE) {
      Status = Flash->Erase (Flash->Context, FlashOffset + Offset);
      if (EFI_ERROR (Status)) {
        DEBUG ((DEBUG_ERROR, "NV store erase failed at 0x%08x: %r\n",
                FlashOffset + Offset, Status));
        goto Error;
      }
    }

    // Reload the erased region and write a fresh variable-store header.
    Status = NvFvbInitializeLayout (&mFvb, Mirror, Flash, FlashOffset, &mLayout);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_ERROR, "NV store initialization failed: %r\n", Status));
      goto Error;
    }
  }

  Status = PcdSet64S (PcdFlashNvStorageVariableBase64, (UINTN)Mirror);
  if (!EFI_ERROR (Status)) {
    Status = PcdSet64S (PcdFlashNvStorageFtwWorkingBase64, (UINTN)Mirror + Layout->VariableSize);
  }

  if (!EFI_ERROR (Status)) {
    Status = PcdSet64S (
               PcdFlashNvStorageFtwSpareBase64,
               (UINTN)Mirror + Layout->VariableSize + Layout->WorkingSize
               );
  }

  if (EFI_ERROR (Status)) {
    goto Error;
  }

  if (BootOnlyWrites) {
    Status = gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_NOTIFY, LockBootStore, NULL,
                                 &gEfiEventExitBootServicesGuid, &ExitEvent);
    if (EFI_ERROR (Status)) { goto Error; }
  }
  Status = gBS->CreateEventEx (
                  EVT_NOTIFY_SIGNAL,
                  TPL_NOTIFY,
                  VirtualAddressChange,
                  NULL,
                  &gEfiEventVirtualAddressChangeGuid,
                  &VirtualEvent
                  );
  if (EFI_ERROR (Status)) {
    goto Error;
  }

  mPath.Memory.StartingAddress = (UINTN)Mirror;
  mPath.Memory.EndingAddress   = (UINTN)Mirror + TotalSize - 1;
  mFtwEvent                    = EfiCreateProtocolNotifyEvent (
                                   &gEfiFaultTolerantWriteProtocolGuid,
                                   TPL_CALLBACK,
                                   FtwReady,
                                   NULL,
                                   &mFtwRegistration
                                   );
  if (!mFtwEvent) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Error;
  }

  Status = gBS->InstallMultipleProtocolInterfaces (
                  &mHandle,
                  &gEfiDevicePathProtocolGuid,
                  &mPath,
                  &gEfiFirmwareVolumeBlockProtocolGuid,
                  &mFvb.Protocol,
                  &gRuyiNvFvbReadyGuid,
                  NULL,
                  NULL
                  );
  if (!EFI_ERROR (Status)) {
    return EFI_SUCCESS;
  }

Error:
  if (ExitEvent) { gBS->CloseEvent (ExitEvent); }
  if (mFtwEvent) {
    gBS->CloseEvent (mFtwEvent);
    mFtwEvent = NULL;
  }

  if (VirtualEvent) {
    gBS->CloseEvent (VirtualEvent);
  }

  FreeAlignedPages (Mirror, Pages);
  return Status;
}

EFI_STATUS
NvStorageInstall (
  CONST NV_FLASH_OPS *Flash, UINT32 FlashOffset, NV_FLASH_VIRTUAL_CHANGE ConvertFlash
  )
{
  STATIC CONST NV_FVB_LAYOUT Layout = NV_DEFAULT_LAYOUT;
  return NvStorageInstallLayout (Flash, FlashOffset, ConvertFlash, &Layout, TRUE, FALSE);
}
