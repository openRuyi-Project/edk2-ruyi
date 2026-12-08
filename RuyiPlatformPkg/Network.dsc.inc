## SPDX-License-Identifier: BSD-2-Clause-Patent
[PcdsFixedAtBuild]
  gEfiMdePkgTokenSpaceGuid.PcdEnforceSecureRngAlgorithms|FALSE

[Components]
  MdeModulePkg/Universal/Disk/RamDiskDxe/RamDiskDxe.inf
!ifdef $(PLATFORM_NETWORK_RNG)
  $(PLATFORM_NETWORK_RNG)
!else
  RuyiPlatformPkg/Drivers/NetworkRngDxe/NetworkRngDxe.inf {
    <LibraryClasses>
      RngLib|MdeModulePkg/Library/BaseRngLibTimerLib/BaseRngLibTimerLib.inf
  }
!endif

!include NetworkPkg/Network.dsc.inc

[PcdsDynamicDefault]
  gEfiNetworkPkgTokenSpaceGuid.PcdIPv4PXESupport|0
  gEfiNetworkPkgTokenSpaceGuid.PcdIPv6PXESupport|0
  gEfiNetworkPkgTokenSpaceGuid.PcdIPv4HttpSupport|FALSE
  gEfiNetworkPkgTokenSpaceGuid.PcdIPv6HttpSupport|FALSE
