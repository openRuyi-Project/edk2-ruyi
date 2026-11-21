/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Library/FdtBoardInfoLib.h>
#include <Library/FdtLib.h>
#include <Library/HiiLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/DevicePath.h>
#include "Settings.h"

extern UINT8 PcieFormsBin[];
extern UINT8 Sg2044PcieSettingsDxeStrings[];
STATIC struct {
  VENDOR_DEVICE_PATH Vendor;
  EFI_DEVICE_PATH_PROTOCOL End;
} mPath = {
  { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof (VENDOR_DEVICE_PATH), 0 } }, SG2044_PCIE_FORMSET_GUID },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

EFI_STATUS EFIAPI
Sg2044SettingsEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  RUYI_BOARD_INFO Info;
  CONST VOID *Fdt;
  EFI_STATUS Status = FdtBoardInfoGet (&Info, &Fdt);
  if (EFI_ERROR (Status) || FdtStringListSearch (Fdt, 0, "compatible", "sophgo,srd3-10") < 0 ||
      PcdGetBool (PcdEmuVariableNvModeEnable)) {
    return EFI_UNSUPPORTED;
  }
  SG2044_LARGE_BAR Setting = { 0 };
  UINTN Size = sizeof (Setting);
  Status = gRT->GetVariable (L"LargeBar", &gSg2044PcieSettingsGuid, NULL, &Size, &Setting);
  if (Status == EFI_NOT_FOUND || Status == EFI_BUFFER_TOO_SMALL ||
      (!EFI_ERROR (Status) && (Size != sizeof (Setting) || Setting.Enabled > 1))) {
    Setting.Enabled = 0;
    Status = gRT->SetVariable (L"LargeBar", &gSg2044PcieSettingsGuid,
                               EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS,
                               sizeof (Setting), &Setting);
  }
  if (EFI_ERROR (Status)) { return Status; }
  EFI_HANDLE Handle = NULL;
  Status = gBS->InstallProtocolInterface (&Handle, &gEfiDevicePathProtocolGuid, EFI_NATIVE_INTERFACE, &mPath);
  if (!EFI_ERROR (Status) &&
      HiiAddPackages (&gSg2044PcieSettingsGuid, Handle, Sg2044PcieSettingsDxeStrings, PcieFormsBin, NULL) == NULL) {
    gBS->UninstallProtocolInterface (Handle, &gEfiDevicePathProtocolGuid, &mPath);
    Status = EFI_OUT_OF_RESOURCES;
  }
  return Status;
}
