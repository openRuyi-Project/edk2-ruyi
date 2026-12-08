/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#pragma once
#include <Uefi.h>

// Forms and string packages must be compiled together so their string IDs match.
typedef struct {
  UINT8         *Forms;
  UINT8         *Strings;
  EFI_STRING_ID CpuModePrompt;
} PLATFORM_SETTINGS_FORM;

// Return NULL to publish the standard Platform Settings form.
CONST PLATFORM_SETTINGS_FORM *PlatformSettingsGetForm (VOID);
