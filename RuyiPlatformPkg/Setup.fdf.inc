## SPDX-License-Identifier: BSD-2-Clause-Patent
[Rule.Common.UEFI_APPLICATION.SETUP]
  FILE APPLICATION = $(NAMED_GUID) {
    UI STRING = "Firmware Setup"
    PE32 PE32 $(INF_OUTPUT)/$(MODULE_NAME).efi
  }
