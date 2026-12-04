## SPDX-License-Identifier: BSD-2-Clause-Patent
[Defines]
  DEFINE X64EMU_ENABLE = TRUE
  DEFINE EMULATION_ENABLE = TRUE
!ifndef $(REQUIRE_PCI_GOP_POLICY)
  DEFINE REQUIRE_PCI_GOP_POLICY = FALSE
!endif

[LibraryClasses]
  PciGopPolicyLib|RuyiPlatformPkg/Library/PciGopPolicyLib/PciGopPolicyLib.inf
!if $(X64EMU_ENABLE) == TRUE
  PciGopLoaderLib|RuyiPlatformPkg/Library/PciGopLoaderLib/PciGopLoaderLib.inf
!else
  PciGopLoaderLib|RuyiPlatformPkg/Library/PciGopLoaderLibNull/PciGopLoaderLibNull.inf
!endif

[PcdsFixedAtBuild]
  gRuyiPlatformTokenSpaceGuid.PcdDriverEmulationAvailable|$(X64EMU_ENABLE)
  gRuyiPlatformTokenSpaceGuid.PcdDriverEmulationDefault|$(EMULATION_ENABLE)

[PcdsDynamicExDefault]
  gMauPkgTokenSpaceGuid.PcdMauEmulationEnabled|FALSE

[Components]
!if $(X64EMU_ENABLE) == TRUE || $(REQUIRE_PCI_GOP_POLICY) == TRUE
  MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf {
    <LibraryClasses>
      NULL|RuyiPlatformPkg/Library/PciGopSecurityLib/PciGopSecurityLib.inf
      RngLib|MdePkg/Library/BaseRngLibNull/BaseRngLibNull.inf
  }
!endif
!if $(X64EMU_ENABLE) == TRUE
  RuyiPlatformPkg/Drivers/EmulatorDxe/EmulatorDxe.inf
!endif
