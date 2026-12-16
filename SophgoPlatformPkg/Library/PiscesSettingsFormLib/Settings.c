/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Library/FdtBoardInfoLib.h>
#include <Library/FdtLib.h>
#include <Library/PcdLib.h>
#include <Library/PlatformSettingsFormLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Protocol/VariableWrite.h>
#include "PiscesSettingsFormLibStrDefs.h"

extern UINT8 MemoryFormBin[];
extern UINT8 PiscesSettingsFormLibStrings[];
STATIC CONST PLATFORM_SETTINGS_FORM mForm = {
  MemoryFormBin, PiscesSettingsFormLibStrings, STRING_TOKEN (STR_CPU_MODE)
};

// A layout change takes effect on the next cold boot.
STATIC EFI_STATUS
EnsureSetting (VOID)
{
  CONST UINT32 Attributes = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS;
  UINT32 StoredAttributes = 0;
  UINT8 Mode = 0;
  UINTN Size = sizeof (Mode);
  EFI_STATUS Status = gRT->GetVariable (L"PiscesHighMemory", &gSg2042PiscesSettingsGuid,
                                        &StoredAttributes, &Size, &Mode);
  if (Status != EFI_NOT_FOUND && Status != EFI_BUFFER_TOO_SMALL && EFI_ERROR (Status)) {
    return Status;
  }
  if (!EFI_ERROR (Status) && Size == sizeof (Mode) && Mode <= 1 && StoredAttributes == Attributes) {
    return EFI_SUCCESS;
  }
  if (Status != EFI_NOT_FOUND && StoredAttributes != Attributes) {
    Status = gRT->SetVariable (L"PiscesHighMemory", &gSg2042PiscesSettingsGuid, 0, 0, NULL);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }
  Mode = 0;
  return gRT->SetVariable (L"PiscesHighMemory", &gSg2042PiscesSettingsGuid, Attributes, sizeof (Mode), &Mode);
}

CONST PLATFORM_SETTINGS_FORM *
PlatformSettingsGetForm (VOID)
{
  RUYI_BOARD_INFO Info;
  CONST VOID *Fdt;
  VOID *VariableWrite;

  if (PcdGetBool (PcdEmuVariableNvModeEnable) ||
      EFI_ERROR (gBS->LocateProtocol (&gEfiVariableWriteArchProtocolGuid, NULL, &VariableWrite)) ||
      EFI_ERROR (FdtBoardInfoGet (&Info, &Fdt)) ||
      FdtStringListSearch (Fdt, 0, "compatible", "sophgo,sg2042-pisces") < 0) {
    return NULL;
  }
  return EFI_ERROR (EnsureSetting ()) ? NULL : &mForm;
}
