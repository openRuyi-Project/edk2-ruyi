## SPDX-License-Identifier: BSD-2-Clause-Patent
[Defines]
!ifndef $(FIRMWARE_VER)
  DEFINE FIRMWARE_VER = EDK II
!endif
!ifndef $(FIRMWARE_VENDOR)
  DEFINE FIRMWARE_VENDOR = openRuyi
!endif

[PcdsFixedAtBuild]
  gEfiMdeModulePkgTokenSpaceGuid.PcdFrontPageLogoEnable|TRUE
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVendor|L"$(FIRMWARE_VENDOR)"
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVersionString|L"$(FIRMWARE_VER)"

[LibraryClasses]
  BootLogoLib|MdeModulePkg/Library/BootLogoLib/BootLogoLib.inf
  BmpSupportLib|MdeModulePkg/Library/BaseBmpSupportLib/BaseBmpSupportLib.inf
  PlatformSettingsFormLib|RuyiPlatformPkg/Library/PlatformSettingsFormLibNull/PlatformSettingsFormLibNull.inf
  RuyiSmbiosLib|RuyiPlatformPkg/Library/RuyiSmbiosLib/RuyiSmbiosLib.inf

[Components]
  RuyiPlatformPkg/Drivers/LogoDxe/LogoDxe.inf
  MdeModulePkg/Universal/Acpi/BootGraphicsResourceTableDxe/BootGraphicsResourceTableDxe.inf
