/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Library/FdtBoardInfoLib.h>
#include <Library/FdtLib.h>
#include <Library/PcdLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/VariableWrite.h>
#include <Library/PlatformSettingsFormLib.h>
#include "Sg2044SettingsFormLibStrDefs.h"

extern UINT8 Sg2044FormsBin[];
extern UINT8 Sg2044SettingsFormLibStrings[];
STATIC CONST PLATFORM_SETTINGS_FORM mForm = {
  Sg2044FormsBin, Sg2044SettingsFormLibStrings, STRING_TOKEN (STR_CPU_MODE)
};

STATIC EFI_STATUS
EnsureSetting (CHAR16 *Name, UINT8 Maximum)
{
  UINT8 Value = 0;
  UINTN Size = sizeof (Value);
  EFI_STATUS Status = gRT->GetVariable (Name, &gSg2044PcieSettingsGuid, NULL, &Size, &Value);
  if (Status == EFI_NOT_FOUND || Status == EFI_BUFFER_TOO_SMALL ||
      (!EFI_ERROR (Status) && (Size != sizeof (Value) || Value > Maximum))) {
    Value = 0;
    Status = gRT->SetVariable (Name, &gSg2044PcieSettingsGuid,
                               EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS,
                               sizeof (Value), &Value);
  }
  return Status;
}

CONST PLATFORM_SETTINGS_FORM *
PlatformSettingsGetForm (VOID)
{
  EFI_STATUS Status;
  RUYI_BOARD_INFO Info;
  CONST VOID *Fdt;
  VOID *VariableWrite;

  if (PcdGetBool (PcdEmuVariableNvModeEnable) ||
      EFI_ERROR (gBS->LocateProtocol (&gEfiVariableWriteArchProtocolGuid, NULL, &VariableWrite)) ||
      EFI_ERROR (FdtBoardInfoGet (&Info, &Fdt)) ||
      (FdtStringListSearch (Fdt, 0, "compatible", "sophgo,srd3-10") < 0 &&
       FdtStringListSearch (Fdt, 0, "compatible", "sophgo,srd3-12") < 0)) {
    return NULL;
  }

  Status = EnsureSetting (L"LargeBar", 1);
  if (!EFI_ERROR (Status)) {
    Status = EnsureSetting (L"Rva23U64Mode", 2);
  }
  return EFI_ERROR (Status) ? NULL : &mForm;
}
