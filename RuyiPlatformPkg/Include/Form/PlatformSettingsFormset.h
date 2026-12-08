// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Form/PlatformSettings.h>
formset
  guid = PLATFORM_FORMSET_GUID,
  title = STRING_TOKEN(STR_TITLE),
  help = STRING_TOKEN(STR_HELP),
  classguid = gEfiIfrFrontPageGuid,
  varstore PLATFORM_CONFIGURATION,
    varid = 1,
    name = PlatformConfig,
    guid = PLATFORM_FORMSET_GUID;
