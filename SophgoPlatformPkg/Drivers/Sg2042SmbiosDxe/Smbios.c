/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/CpuMmioAddressLib.h>
#include <PiDxe.h>
#include <IndustryStandard/SmBios.h>
#include <Library/RuyiSmbiosLib.h>
#include <Library/BaseLib.h>
#include <Library/FdtBoardInfoLib.h>
#include <Library/FdtLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/IoLib.h>
#include <Library/PrintLib.h>
#include "Platform.h"
#include <Library/HobLib.h>
#include <Library/UefiBootServicesTableLib.h>

STATIC EFI_STATUS
AddMappedRange (EFI_SMBIOS_PROTOCOL *Smbios, EFI_SMBIOS_HANDLE ArrayHandle,
                UINT64 Base, UINT64 Size)
{
  SMBIOS_TABLE_TYPE19 Range = { 0 };
  EFI_SMBIOS_HANDLE Handle;

  if (!Size || Base > MAX_UINT64 - (Size - 1)) {
    return EFI_COMPROMISED_DATA;
  }
  Range.Hdr.Type                = SMBIOS_TYPE_MEMORY_ARRAY_MAPPED_ADDRESS;
  Range.Hdr.Length              = sizeof (Range);
  Range.MemoryArrayHandle       = ArrayHandle;
  Range.PartitionWidth          = 1;
  Range.StartingAddress         = Range.EndingAddress = MAX_UINT32;
  Range.ExtendedStartingAddress = Base;
  Range.ExtendedEndingAddress   = Base + Size - 1;
  return RuyiSmbiosAddRecord (Smbios, &Range.Hdr, NULL, 0, &Handle);
}

STATIC EFI_STATUS
AddPiscesMemoryRanges (CONST VOID *Fdt, EFI_SMBIOS_PROTOCOL *Smbios, EFI_SMBIOS_HANDLE ArrayHandle)
{
  INT32 Node, Length;
  EFI_STATUS Status = EFI_NOT_FOUND;

  // High native banks are available to the OS even when UEFI cannot
  // identity-map them. The handoff DT describes both sockets.
  if (FdtAddressCells (Fdt, 0) != 2 || FdtSizeCells (Fdt, 0) != 2) {
    return EFI_UNSUPPORTED;
  }
  FdtForEachSubnode (Node, Fdt, 0) {
    if (FdtStringListSearch (Fdt, Node, "device_type", "memory") < 0 ||
        !FdtNodeEnabled (Fdt, Node)) {
      continue;
    }

    CONST UINT64 *Reg = FdtGetProp (Fdt, Node, "reg", &Length);
    if (!Reg || Length <= 0 || (Length % 16)) {
      return EFI_COMPROMISED_DATA;
    }
    for (INT32 Index = 0; Index < Length / 8; Index += 2) {
      Status = AddMappedRange (Smbios, ArrayHandle, Fdt64ToCpu (ReadUnaligned64 (Reg + Index)),
                               Fdt64ToCpu (ReadUnaligned64 (Reg + Index + 1)));
      if (EFI_ERROR (Status)) { return Status; }
    }
  }
  return Status;
}

STATIC EFI_STATUS
CountPiscesCores (CONST VOID *Fdt, UINT8 Total[2], UINT8 Enabled[2])
{
  INT32 Node, Length;
  INT32 Cpus = FdtPathOffset (Fdt, "/cpus");
  UINT64 Seen[2] = { 0, 0 };

  if (Cpus < 0) { return EFI_COMPROMISED_DATA; }
  FdtForEachSubnode (Node, Fdt, Cpus) {
    if (FdtStringListSearch (Fdt, Node, "device_type", "cpu") < 0) { continue; }
    CONST UINT32 *Reg = FdtGetProp (Fdt, Node, "reg", &Length);
    if (!Reg || Length != sizeof (*Reg)) { return EFI_COMPROMISED_DATA; }
    UINT32 Hart = Fdt32ToCpu (*Reg);
    UINTN Socket = Hart / 64;
    UINT64 Mask = LShiftU64 (1, Hart % 64);
    if (Socket >= 2 || (Seen[Socket] & Mask)) { return EFI_COMPROMISED_DATA; }
    Seen[Socket] |= Mask;
    Total[Socket]++;
    if (FdtNodeEnabled (Fdt, Node)) { Enabled[Socket]++; }
  }
  return (Total[0] && Total[1]) ? EFI_SUCCESS : EFI_COMPROMISED_DATA;
}

EFI_STATUS EFIAPI
PublishSophgoInfo (
  EFI_HANDLE        Image,
  EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_SMBIOS_PROTOCOL     *Smbios;
  EFI_SMBIOS_HANDLE       Handle, ArrayHandle;
  RUYI_BOARD_INFO        Info;
  SMBIOS_TABLE_TYPE0      Bios   = { 0 };
  SMBIOS_TABLE_TYPE1      System = { 0 };
  SMBIOS_TABLE_TYPE4      Cpu    = { 0 };
  SMBIOS_TABLE_TYPE16     Array  = { 0 };
  SMBIOS_TABLE_TYPE17     Memory = { 0 };
  EFI_HOB_GENERIC_HEADER  *Hob;
  CONST CHAR8             *SystemStrings[] = { "SOPHGO", NULL };
  CONST CHAR8             *CpuStrings[]    = { "SoC", "T-Head", mCpuName };
  CONST CHAR8             *MemoryStrings[] = { "Onboard DDR4" };
  CONST VOID              *Fdt;
  EFI_STATUS              Status;
  UINT64                  MiB;
  CHAR8                   Locator[24], SocketLabel[16];
  UINT8                   Cores[2] = { 0, 0 }, Enabled[2] = { 0, 0 };
  BOOLEAN                 Pisces;

  Status = FdtBoardInfoGet (&Info, &Fdt);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&Smbios);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Bios.Hdr.Type                               = SMBIOS_TYPE_BIOS_INFORMATION;
  Bios.Hdr.Length                             = sizeof (Bios);


  Bios.BiosSize                               = 0xff;
  Bios.ExtendedBiosSize.Size                  = 64;
  Bios.BIOSCharacteristicsExtensionBytes[1]   = BIT3;
  Bios.EmbeddedControllerFirmwareMajorRelease = 0xff;
  Bios.EmbeddedControllerFirmwareMinorRelease = 0xff;
  Status                                      = RuyiSmbiosAddBiosRecord (Smbios, &Bios, &Handle);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  System.Hdr.Type     = SMBIOS_TYPE_SYSTEM_INFORMATION;
  System.Hdr.Length   = sizeof (System);
  System.Manufacturer = 1;
  System.ProductName  = 2;
  System.WakeUpType   = SystemWakeupTypeUnknown;
  SystemStrings[0] = (FdtStringListSearch (Fdt, 0, "compatible", "milkv,pioneer") >= 0) ? "Milk-V" : "SOPHGO";
  SystemStrings[1]    = Info.Model;
  Status              = RuyiSmbiosAddRecord (Smbios, &System.Hdr, SystemStrings, ARRAY_SIZE (SystemStrings), &Handle);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Cpu.Hdr.Type              = SMBIOS_TYPE_PROCESSOR_INFORMATION;
  Cpu.Hdr.Length            = sizeof (Cpu);
  Cpu.Socket                = 1;
  Cpu.ProcessorManufacturer = 2;
  Cpu.ProcessorVersion      = 3;
  Cpu.ProcessorType         = CentralProcessor;
  Cpu.ProcessorFamily       = ProcessorFamilyIndicatorFamily2;
  Cpu.ProcessorFamily2      = ProcessorFamilyRiscVRV64;
  Pisces = FdtStringListSearch (Fdt, 0, "compatible", "sophgo,sg2042-pisces") >= 0;
  UINTN Sockets = Pisces ? 2 : 1;
  if (Pisces) {
    Status = CountPiscesCores (Fdt, Cores, Enabled);
    if (EFI_ERROR (Status)) { return Status; }
  } else {
    Cores[0] = Enabled[0] = (UINT8)Info.CoreCount;
  }
  Info.CpuRate              = CpuClock (Fdt);
  Cpu.CurrentSpeed          = (UINT16)MIN (Info.CpuRate / 1000000, MAX_UINT16);
  Cpu.Status                = 0x41;
  Cpu.L1CacheHandle         = Cpu.L2CacheHandle = Cpu.L3CacheHandle = 0xffff;
  for (UINTN Socket = 0; Socket < Sockets; Socket++) {
    if (Pisces) {
      AsciiSPrint (SocketLabel, sizeof (SocketLabel), "Socket %u", (UINT32)Socket);
      CpuStrings[0] = SocketLabel;
    }
    // The clock driver measures the PLL on the primary socket.
    if (Socket != 0) { Cpu.CurrentSpeed = 0; }
    Cpu.CoreCount = Cpu.ThreadCount = Cpu.CoreCount2 = Cpu.ThreadCount2 = Cores[Socket];
    Cpu.EnabledCoreCount = Cpu.EnabledCoreCount2 = Cpu.ThreadEnabled = Enabled[Socket];
    Status = RuyiSmbiosAddRecord (Smbios, &Cpu.Hdr, CpuStrings, ARRAY_SIZE (CpuStrings), &Handle);
    if (EFI_ERROR (Status)) { return Status; }
  }

  Array.Hdr.Type                     = SMBIOS_TYPE_PHYSICAL_MEMORY_ARRAY;
  Array.Hdr.Length                   = sizeof (Array);
  Array.Location                     = MemoryArrayLocationSystemBoard;
  Array.Use                          = MemoryArrayUseSystemMemory;
  Array.MemoryErrorCorrection        = MemoryErrorCorrectionUnknown;
  Array.MemoryErrorInformationHandle = 0xfffe;
  // Each Pisces socket can map 256 GiB below its PCIe apertures.
  Array.MaximumCapacity = (Pisces ? SIZE_512GB : SIZE_128GB) / SIZE_1KB;
  Array.NumberOfMemoryDevices = mMemoryDevices * Sockets;
  Status                      = RuyiSmbiosAddRecord (Smbios, &Array.Hdr, NULL, 0, &ArrayHandle);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (UINTN Slot = 0; Slot < Array.NumberOfMemoryDevices; Slot++) {
    Status = MemoryDevice (Pisces, Slot, Info.MemorySize, &MiB, &Memory, Locator, sizeof (Locator));
    if (EFI_ERROR (Status)) { return Status; }
    MemoryStrings[0] = Locator;
    if (MiB != MAX_UINT64 && MiB > 0x7fffffff) {
      return EFI_UNSUPPORTED;
    }

    Memory.Hdr.Type                                          = SMBIOS_TYPE_MEMORY_DEVICE;
    Memory.Hdr.Length                                        = sizeof (Memory);
    Memory.MemoryArrayHandle                                 = ArrayHandle;
    Memory.MemoryErrorInformationHandle                      = 0xfffe;
    Memory.MemoryTechnology                                  = MemoryTechnologyDram;
    Memory.MemoryOperatingModeCapability.Bits.VolatileMemory = 1;
    Memory.VolatileSize                                      = MiB == MAX_UINT64 ? MAX_UINT64 : MiB * SIZE_1MB;
    Memory.DeviceLocator                                     = 1;
    Memory.Size                                              = MiB == MAX_UINT64 ? MAX_UINT16 : (UINT16)MIN (MiB, 0x7fff);
    Memory.ExtendedSize                                      = Memory.Size == 0x7fff ? (UINT32)MiB : 0;

    Status = RuyiSmbiosAddRecord (Smbios, &Memory.Hdr, MemoryStrings, ARRAY_SIZE (MemoryStrings), &Handle);
    if (EFI_ERROR (Status)) {
      return Status;
    }

  }

  if (Pisces) {
    return AddPiscesMemoryRanges (Fdt, Smbios, ArrayHandle);
  }

  for (Hob = GetHobList (); !END_OF_HOB_LIST (Hob); Hob = GET_NEXT_HOB (Hob)) {
    EFI_HOB_RESOURCE_DESCRIPTOR  *Resource;
    if (Hob->HobType != EFI_HOB_TYPE_RESOURCE_DESCRIPTOR) {
      continue;
    }

    Resource = (VOID *)Hob;
    if (Resource->ResourceType != EFI_RESOURCE_SYSTEM_MEMORY) {
      continue;
    }

    Status = AddMappedRange (Smbios, ArrayHandle, Resource->PhysicalStart, Resource->ResourceLength);
    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  return EFI_SUCCESS;
}
