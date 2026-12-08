## SPDX-License-Identifier: BSD-2-Clause-Patent
INF MdeModulePkg/Universal/Disk/RamDiskDxe/RamDiskDxe.inf
!ifdef $(PLATFORM_NETWORK_RNG)
INF $(PLATFORM_NETWORK_RNG)
!else
INF RuyiPlatformPkg/Drivers/NetworkRngDxe/NetworkRngDxe.inf
!endif
!include NetworkPkg/Network.fdf.inc
