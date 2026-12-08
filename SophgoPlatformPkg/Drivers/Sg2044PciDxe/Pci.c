/** @file
  SG2044 DesignWare root bridges. The HNI and iATU layouts are from
  SOPHGO's SG2044 PciPlatformLib.
  Copyright (c) 2024, SOPHGO Inc. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#include <Uefi.h>
#include "LargeBar.h"
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <IndustryStandard/Pci22.h>
#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/FdtBoardInfoLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/HobLib.h>
#include <Library/TimerLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/PciHostBridgeResourceAllocation.h>
#include <Protocol/PciIo.h>
#include <Protocol/PlatformPciController.h>

#define ATU_STRIDE         0x200
#define ATU_INBOUND        0x100
#define ATU_INCREASE_SIZE  BIT13
#define ATU_ENABLE         BIT31
#define ATU_MEM            0
#define ATU_IO             2
#define ATU_CFG0           4
#define ATU_CFG1           5
#define SII_CORE_READY     0x45c
#define SII_LTSSM          0x458
#define DBI_PORT_DEBUG1    0x72c
#define DBI_RO_WRITE       0x8bc
#define HNI_ENABLE         0xc60
#define HNI_HIGH_START     0xc64
#define HNI_HIGH_END       0xc68
#define HNI_LOW_RANGE      0xc6c
#define CONFIG_DELAY_US    100000
#define ATU_BANKS          32

typedef struct {
  ACPI_HID_DEVICE_PATH      Hid;
  EFI_DEVICE_PATH_PROTOCOL  End;
} ROOT_PATH;

typedef struct {
  UINTN      Dbi;
  UINTN      Atu;
  UINTN      Config;
  UINTN      App;
  UINT64     IoCpu;
  ROOT_PATH  Path;
  BOOLEAN    ConfigReady;
} SG2044_PORT;

// Linux numbers the shared ports 0..4. SRD3-12 adds the second x4 port
// of C2C1 wrapper 0 as domain 5, between firmware segments 4 and 6.
STATIC CONST UINT8                    mSegments[] = { 0, 2, 4, 6, 8, 5 };
STATIC SG2044_PORT                    mPorts[ARRAY_SIZE (mSegments)];
STATIC PCI_ROOT_BRIDGE                mRoots[ARRAY_SIZE (mSegments)];
STATIC UINT64                         mIoBases[ARRAY_SIZE (mSegments)];
STATIC RUYI_MULTI_ROOT_PCI_CONTROLLER mHost;

STATIC EFI_STATUS
MapResource (CONST VOID *Fdt, INT32 Node, CONST CHAR8 *Name, UINTN Minimum, UINTN *Base)
{
  INT32 Index = FdtStringListSearch (Fdt, Node, "reg-names", Name);
  if (Index < 0) {
    return EFI_NOT_FOUND;
  }
  EFI_STATUS Status = FdtGetMmio (Fdt, Node, Index, Minimum, Base, NULL);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  return FdtMapMmio (*Base, Minimum);
}

STATIC UINT64
Cells64 (CONST UINT32 *Cells)
{
  return LShiftU64 (Fdt32ToCpu (Cells[0]), 32) | Fdt32ToCpu (Cells[1]);
}

STATIC EFI_STATUS
ReadPort (CONST VOID *Fdt, INT32 Node, SG2044_PORT *Port, PCI_ROOT_BRIDGE *Root)
{
  INT32        Len;
  CONST UINT32 *P = FdtGetProp (Fdt, Node, "linux,pci-domain", &Len);
  if ((P == NULL) || (Len != 4) || (Fdt32ToCpu (*P) >= ARRAY_SIZE (mSegments))) {
    return EFI_COMPROMISED_DATA;
  }
  UINT32 Domain = Fdt32ToCpu (*P);
  Root->Segment = mSegments[Domain];
  P = FdtGetProp (Fdt, Node, "bus-range", &Len);
  if ((P == NULL) || (Len != 8) || (P[0] != 0) || (Fdt32ToCpu (P[1]) != 255)) {
    return EFI_UNSUPPORTED;
  }
  Root->Bus.Limit = 255;
  Root->Io.Base = Root->Mem.Base = Root->PMem.Base = MAX_UINT64;
  Root->MemAbove4G.Base = Root->PMemAbove4G.Base = MAX_UINT64;
  Root->Supports = EFI_PCI_IO_ATTRIBUTE_IO | EFI_PCI_IO_ATTRIBUTE_MEMORY |
                   EFI_PCI_IO_ATTRIBUTE_BUS_MASTER | EFI_PCI_ATTRIBUTE_DUAL_ADDRESS_CYCLE;
  Root->Attributes = Root->Supports & ~EFI_PCI_ATTRIBUTE_DUAL_ADDRESS_CYCLE;
  // The bus allocator combines MEM and PMEM into low and high pools.
  // The Type-1 bridge keeps non-prefetchable BARs below 4 GiB.
  Root->AllocationAttributes = EFI_PCI_HOST_BRIDGE_COMBINE_MEM_PMEM | EFI_PCI_HOST_BRIDGE_MEM64_DECODE;
  Root->DmaAbove4G = TRUE;

  P = FdtGetProp (Fdt, Node, "ranges", &Len);
  if ((P == NULL) || (Len != 3 * 7 * sizeof (*P))) {
    return EFI_COMPROMISED_DATA;
  }
  for (UINTN I = 0; I < 3; I++, P += 7) {
    UINT32 Flags = Fdt32ToCpu (*P);
    UINT64 Pci = Cells64 (&P[1]);
    UINT64 Cpu = Cells64 (&P[3]);
    UINT64 Size = Cells64 (&P[5]);
    PCI_ROOT_BRIDGE_APERTURE *Aperture;
    if (!Size || ((Cpu | Pci | Size) & EFI_PAGE_MASK) ||
        (Cpu > MAX_UINT64 - (Size - 1)) || (Pci > MAX_UINT64 - (Size - 1))) {
      return EFI_COMPROMISED_DATA;
    }
    switch (Flags) {
      case 0x01000000:
        if ((Pci != 0) || (Size != SIZE_1MB) || ((Cpu + Size - 1) >> 48)) {
          return EFI_UNSUPPORTED;
        }
        Aperture = &Root->Io;
        Port->IoCpu = Cpu;
        // CPU I/O uses a 32-bit GCD port space shared by all segments.
        // Give each segment its own 1 MiB slice. PciCpuIo2Dxe resolves it.
        Aperture->Translation = Pci - (UINT64)(Domain + 1) * SIZE_1MB;
        break;
      case 0x02000000:
        if ((Pci + Size - 1 > MAX_UINT32) || (Cpu + Size - 1 > MAX_UINT32)) {
          return EFI_UNSUPPORTED;
        }
        Aperture = &Root->Mem;
        Aperture->Translation = Pci - Cpu;
        break;
      case 0x43000000:
        if ((Pci <= MAX_UINT32) || (Cpu <= MAX_UINT32) || ((Cpu + Size - 1) >> 48)) {
          return EFI_UNSUPPORTED;
        }
        Aperture = &Root->MemAbove4G;
        Aperture->Translation = Pci - Cpu;
        break;
      default:
        return EFI_UNSUPPORTED;
    }
    if (Aperture->Base != MAX_UINT64) {
      return EFI_COMPROMISED_DATA;
    }
    Aperture->Base = Pci;
    Aperture->Limit = Pci + Size - 1;
  }

  EFI_STATUS Status = MapResource (Fdt, Node, "app", EFI_PAGE_SIZE, &Port->App);
  if (!EFI_ERROR (Status)) {
    Status = MapResource (Fdt, Node, "dbi", EFI_PAGE_SIZE, &Port->Dbi);
  }
  if (!EFI_ERROR (Status)) {
    Status = MapResource (Fdt, Node, "atu", ATU_BANKS * ATU_STRIDE, &Port->Atu);
  }
  if (!EFI_ERROR (Status)) {
    Status = MapResource (Fdt, Node, "config", EFI_PAGE_SIZE, &Port->Config);
  }
  if (EFI_ERROR (Status)) {
    return Status;
  }
  // Config and I/O precede BAR space in the same HNI aperture (high on
  // standard ports, low on segment 0 with Large BAR enabled).
  UINT64 High = Root->MemAbove4G.Base - Root->MemAbove4G.Translation;
  UINT64 Low = Root->Mem.Base - Root->Mem.Translation;
  BOOLEAN LowConfig = Port->Config <= MAX_UINT32;
  if (((Port->IoCpu <= MAX_UINT32) != LowConfig) || (Port->Config & (SIZE_64KB - 1)) ||
      (Port->IoCpu < Port->Config + EFI_PAGE_SIZE) ||
      ((LowConfig ? Low : High) < Port->IoCpu + SIZE_1MB)) {
    return EFI_UNSUPPORTED;
  }
  return FdtMapMmio (Port->IoCpu, SIZE_1MB);
}

STATIC EFI_STATUS
SetWindow (UINTN Base, UINT32 Type, UINT64 Source, UINT64 Target, UINT64 Size)
{
  if (!Size || ((Source | Target | Size) & EFI_PAGE_MASK) ||
      (Source > MAX_UINT64 - (Size - 1)) || (Target > MAX_UINT64 - (Size - 1))) {
    return EFI_INVALID_PARAMETER;
  }
  UINT64 Limit = Source + Size - 1;
  MmioWrite32 (Base + 4, 0);
  MmioWrite32 (Base + 8, (UINT32)Source);
  MmioWrite32 (Base + 0x0c, (UINT32)(Source >> 32));
  MmioWrite32 (Base + 0x10, (UINT32)Limit);
  MmioWrite32 (Base + 0x20, (UINT32)(Limit >> 32));
  MmioWrite32 (Base + 0x14, (UINT32)Target);
  MmioWrite32 (Base + 0x18, (UINT32)(Target >> 32));
  MmioWrite32 (Base, Type | ATU_INCREASE_SIZE);
  MemoryFence ();
  MmioWrite32 (Base + 4, ATU_ENABLE);
  for (UINTN Retry = 0; Retry < 100; Retry++) {
    if ((MmioRead32 (Base + 4) & ATU_ENABLE) != 0) {
      if (MmioRead32 (Base + 8) == (UINT32)Source &&
          MmioRead32 (Base + 0x0c) == (UINT32)(Source >> 32) &&
          MmioRead32 (Base + 0x10) == (UINT32)Limit &&
          MmioRead32 (Base + 0x20) == (UINT32)(Limit >> 32) &&
          MmioRead32 (Base + 0x14) == (UINT32)Target &&
          MmioRead32 (Base + 0x18) == (UINT32)(Target >> 32)) {
        return EFI_SUCCESS;
      }
      MmioWrite32 (Base + 4, 0);
      return EFI_UNSUPPORTED;
    }
    MicroSecondDelay (10);
  }
  MmioWrite32 (Base + 4, 0);
  return EFI_TIMEOUT;
}

typedef struct {
  UINT64 Start;
  UINT64 Size;
} DMA_RANGE;

// SEC records OpenSBI, CBMEM and the DT reserve map in allocation HOBs.
// Map only the remaining DRAM, without including MMIO or joining holes.
STATIC EFI_STATUS
GetDmaRanges (UINT64 Base, UINT64 Size, DMA_RANGE *Ranges, UINTN *Count)
{
  CONST VOID *Hobs = GetHobList ();
  UINT64 End = Base + Size;
  UINT64 Cursor = Base;
  *Count = 0;
  while (Cursor < End) {
    UINT64 Next = End;
    UINT64 Resume = End;
    for (EFI_PEI_HOB_POINTERS Hob = { .Raw = (VOID *)Hobs }; !END_OF_HOB_LIST (Hob);
         Hob.Raw = GET_NEXT_HOB (Hob)) {
      if (GET_HOB_TYPE (Hob) != EFI_HOB_TYPE_MEMORY_ALLOCATION) {
        continue;
      }
      EFI_HOB_MEMORY_ALLOCATION_HEADER *Allocation = &Hob.MemoryAllocation->AllocDescriptor;
      if (Allocation->MemoryType != EfiReservedMemoryType || Allocation->MemoryLength == 0) {
        continue;
      }
      UINT64 Start = Allocation->MemoryBaseAddress;
      if (Allocation->MemoryLength > MAX_UINT64 - Start) {
        return EFI_COMPROMISED_DATA;
      }
      UINT64 Limit = Start + Allocation->MemoryLength;
      if ((Limit <= Cursor) || (Start >= End)) {
        continue;
      }
      if ((Start | Limit) & EFI_PAGE_MASK) {
        return EFI_COMPROMISED_DATA;
      }
      Start = MAX (Start, Cursor);
      if (Start < Next || ((Start == Next) && (Limit > Resume))) {
        Next = Start;
        Resume = MIN (Limit, End);
      }
    }
    if (Next > Cursor) {
      if (*Count == ATU_BANKS) {
        return EFI_OUT_OF_RESOURCES;
      }
      Ranges[*Count].Start = Cursor;
      Ranges[(*Count)++].Size = Next - Cursor;
    }
    Cursor = Resume;
  }
  return (*Count != 0) ? EFI_SUCCESS : EFI_NOT_FOUND;
}

STATIC BOOLEAN
LinkUp (CONST SG2044_PORT *Port)
{
  return (MmioRead32 (Port->Dbi + DBI_PORT_DEBUG1) & (BIT4 | BIT29)) == BIT4;
}

STATIC VOID
DisableWindows (CONST SG2044_PORT *Port)
{
  MmioAnd32 (Port->App + HNI_ENABLE, ~(UINT32)(BIT0 | BIT1));
  for (UINTN Index = 0; Index < ATU_BANKS; Index++) {
    UINTN Window = Port->Atu + Index * ATU_STRIDE;
    MmioWrite32 (Window + 4, 0);
    MmioWrite32 (Window + ATU_INBOUND + 4, 0);
  }
}

STATIC EFI_STATUS
EnablePort (SG2044_PORT *Port, PCI_ROOT_BRIDGE *Root, CONST DMA_RANGE *Ram, UINTN RangeCount)
{
  if (!(MmioRead32 (Port->App + SII_CORE_READY) & BIT8) ||
      !(MmioRead32 (Port->App + SII_LTSSM) & BIT0)) {
    return EFI_NOT_READY;
  }
  UINTN Dbi = Port->Dbi, Atu = Port->Atu, App = Port->App;
  UINT64 Low = Root->Mem.Base - Root->Mem.Translation;
  UINT64 LowEnd = Root->Mem.Limit - Root->Mem.Translation;
  UINT64 High = Root->MemAbove4G.Base - Root->MemAbove4G.Translation;
  UINT64 HighEnd = Root->MemAbove4G.Limit - Root->MemAbove4G.Translation;
  DisableWindows (Port);
  UINT64 HighStart = (Port->Config > MAX_UINT32) ? Port->Config : High;
  UINT64 LowStart = MIN (Low, Port->Config);
  MmioWrite32 (App + HNI_HIGH_START, (UINT32)(HighStart >> 16));
  MmioWrite32 (App + HNI_HIGH_END, (UINT32)(HighEnd >> 16));
  MmioWrite32 (App + HNI_LOW_RANGE, (UINT32)(LowStart >> 16) | ((UINT32)LowEnd & 0xffff0000));

  EFI_STATUS Status = SetWindow (Atu + ATU_STRIDE, ATU_IO, Port->IoCpu, Root->Io.Base, SIZE_1MB);
  if (!EFI_ERROR (Status)) {
    Status = SetWindow (Atu + 3 * ATU_STRIDE, ATU_MEM, Low, Root->Mem.Base, LowEnd - Low + 1);
  }
  if (!EFI_ERROR (Status)) {
    Status = SetWindow (Atu + 4 * ATU_STRIDE, ATU_MEM, High, Root->MemAbove4G.Base, HighEnd - High + 1);
  }
  for (UINTN I = 0; I < RangeCount && !EFI_ERROR (Status); I++) {
    UINTN Window = Atu + ATU_INBOUND + I * ATU_STRIDE;
    Status = SetWindow (Window, ATU_MEM, Ram[I].Start, Ram[I].Start, Ram[I].Size);
  }
  if (EFI_ERROR (Status)) {
    DisableWindows (Port);
    return Status;
  }

  MmioWrite16 (Dbi + PCI_COMMAND_OFFSET, 0);
  MmioWrite32 (Dbi + PCI_BRIDGE_PRIMARY_BUS_REGISTER_OFFSET, 0);
  MmioOr32 (Dbi + DBI_RO_WRITE, BIT0);
  MmioWrite8 (Dbi + PCI_CLASSCODE_OFFSET, 0);
  MmioWrite8 (Dbi + PCI_CLASSCODE_OFFSET + 1, PCI_CLASS_BRIDGE_P2P);
  MmioWrite8 (Dbi + PCI_CLASSCODE_OFFSET + 2, PCI_CLASS_BRIDGE);
  // SG2044 root ports do not support L0s/L1. The PCIe capability is at 0x70.
  MmioAnd16 (Dbi + 0x80, (UINT16)~(BIT0 | BIT1));
  MmioAnd32 (Dbi + 0x7c, ~(UINT32)(BIT10 | BIT11));
  MmioAnd32 (Dbi + DBI_RO_WRITE, ~(UINT32)BIT0);
  MmioOr32 (App + HNI_ENABLE, BIT0 | BIT1);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Config (UINT16 Segment, UINT8 Bus, UINT8 Device, UINT8 Function, UINT16 Register,
        UINTN Width, BOOLEAN Write, UINT32 *Value)
{
  if ((Value == NULL) || (Device >= 32) || (Function >= 8) ||
      ((Width != 1) && (Width != 2) && (Width != 4)) ||
      (Register >= EFI_PAGE_SIZE) || (Register & (Width - 1))) {
    return EFI_INVALID_PARAMETER;
  }
  UINTN Index;
  for (Index = 0; Index < mHost.Count && mRoots[Index].Segment != Segment; Index++) {
  }
  if ((Index == mHost.Count) || ((Bus == 0) && (Device || Function)) || ((Bus == 1) && Device)) {
    return EFI_NOT_FOUND;
  }
  SG2044_PORT *Port = &mPorts[Index];
  if (Bus != 0 && !Port->ConfigReady && LinkUp (Port)) {
    // An endpoint that was still training when DXE started needs the
    // PCIe post-link delay before its first configuration transaction.
    MicroSecondDelay (CONFIG_DELAY_US);
    Port->ConfigReady = LinkUp (Port);
  }
  EFI_TPL Old = gBS->RaiseTPL (TPL_HIGH_LEVEL);
  EFI_STATUS Status = EFI_SUCCESS;
  UINTN Base = Port->Dbi;
  if (Bus != 0) {
    if (!LinkUp (Port) || !Port->ConfigReady) {
      Port->ConfigReady = FALSE;
      Status = EFI_NOT_READY;
    } else {
      Base = Port->Config;
      UINT32 Bdf = ((UINT32)Bus << 24) | ((UINT32)Device << 19) | ((UINT32)Function << 16);
      Status = SetWindow (Port->Atu, (Bus == 1) ? ATU_CFG0 : ATU_CFG1, Base, Bdf, EFI_PAGE_SIZE);
    }
  }
  if (!EFI_ERROR (Status)) {
    UINTN Address = Base + Register;
    if (Write) {
      if (Width == 1) { MmioWrite8 (Address, (UINT8)*Value); }
      else if (Width == 2) { MmioWrite16 (Address, (UINT16)*Value); }
      else { MmioWrite32 (Address, *Value); }
    } else {
      if (Width == 1) { *Value = MmioRead8 (Address); }
      else if (Width == 2) { *Value = MmioRead16 (Address); }
      else { *Value = MmioRead32 (Address); }
    }
  }
  gBS->RestoreTPL (Old);
  return Status;
}

// The two C2C0 windows overlap across profiles. Retire the old decodes
// before enabling either new window, including the donor port omitted in LB.
STATIC EFI_STATUS
QuiesceC2c0 (CONST VOID *Tree, UINTN *DonorApp)
{
  STATIC CONST CHAR8 *CONST Names[] = { "/soc/pcie@6c00000000", "/soc/pcie@6c00400000" };
  SG2044_PORT Ports[2] = { 0 };
  for (UINTN I = 0; I < ARRAY_SIZE (Ports); I++) {
    INT32 Node = FdtPathOffset (Tree, Names[I]);
    EFI_STATUS Status = MapResource (Tree, Node, "app", EFI_PAGE_SIZE, &Ports[I].App);
    if (!EFI_ERROR (Status)) { Status = MapResource (Tree, Node, "atu", ATU_BANKS * ATU_STRIDE, &Ports[I].Atu); }
    if (EFI_ERROR (Status)) { return Status; }
  }
  for (UINTN I = 0; I < ARRAY_SIZE (Ports); I++) {
    MmioAnd32 (Ports[I].App + HNI_ENABLE, ~(UINT32)(BIT0 | BIT1));
    if (MmioRead32 (Ports[I].App + SII_CORE_READY) & BIT8) { DisableWindows (&Ports[I]); }
  }
  *DonorApp = Ports[0].App;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
ReadRoots (CONST VOID *Fdt, UINTN *Count)
{
  UINT32 Segments = 0;
  INT32 Node = -1;
  *Count = 0;
  ZeroMem (mPorts, sizeof (mPorts));
  ZeroMem (mRoots, sizeof (mRoots));
  while ((Node = FdtNodeOffsetByCompatible (Fdt, Node, "sophgo,sg2044-pcie")) >= 0) {
    if (!FdtNodeEnabled (Fdt, Node)) { continue; }
    if (*Count >= ARRAY_SIZE (mPorts)) { return EFI_COMPROMISED_DATA; }
    EFI_STATUS Status = ReadPort (Fdt, Node, &mPorts[*Count], &mRoots[*Count]);
    if (EFI_ERROR (Status)) { return Status; }
    UINT32 Bit = 1U << mRoots[*Count].Segment;
    if (Segments & Bit) { return EFI_COMPROMISED_DATA; }
    Segments |= Bit;
    (*Count)++;
  }
  return *Count ? EFI_SUCCESS : EFI_NOT_FOUND;
}

EFI_STATUS EFIAPI
Sg2044PciEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  CONST VOID *Fdt;
  RUYI_BOARD_INFO Info;
  EFI_STATUS Status = FdtBoardInfoGet (&Info, &Fdt);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  // The SG2044 CPU-mode handoff has one contiguous DRAM bank.
  UINTN RamBase, RamSize;
  INT32 Node = FdtPathOffset (Fdt, "/memory@80000000");
  Status = FdtGetMmio (Fdt, Node, 0, EFI_PAGE_SIZE, &RamBase, &RamSize);
  if (EFI_ERROR (Status) || ((RamBase | RamSize) & EFI_PAGE_MASK)) {
    return EFI_COMPROMISED_DATA;
  }

  DMA_RANGE Ram[ATU_BANKS];
  UINTN RangeCount;
  Status = GetDmaRanges (RamBase, RamSize, Ram, &RangeCount);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  UINT8 Selected = 0;
  UINTN Bytes = sizeof (Selected), Count = 0, DonorApp = 0;
  BOOLEAN LargeBar = FALSE;
  VOID *PendingFdt = NULL;
  Status = gRT->GetVariable (L"LargeBar", &gSg2044PcieSettingsGuid, NULL, &Bytes, &Selected);
  if (!EFI_ERROR (Status) && Bytes == sizeof (Selected) && Selected == 1) {
    VOID *Tree = NULL;
    Status = Sg2044LargeBarTree (Fdt, &Tree);
    if (!EFI_ERROR (Status)) { Status = ReadRoots (Tree, &Count); }
    if (!EFI_ERROR (Status)) { Status = QuiesceC2c0 (Tree, &DonorApp); }
    if (!EFI_ERROR (Status)) {
      Status = EFI_NOT_FOUND;
      for (UINTN I = 0; I < Count; I++) {
        if (mRoots[I].Segment == 0) {
          Status = EnablePort (&mPorts[I], &mRoots[I], Ram, RangeCount);
          break;
        }
      }
    }
    if (!EFI_ERROR (Status)) {
      // Commit after segment 0's complete hardware map has read back.
      PendingFdt = Tree;
      Tree = NULL;
      LargeBar = TRUE;
    } else {
      DEBUG ((DEBUG_WARN, "SG2044 Large BAR unavailable (%r), using standard layout\n", Status));
    }
    if (Tree != NULL) { FreePool (Tree); }
  }
  if (!LargeBar) {
    Status = ReadRoots (Fdt, &Count);
    if (!EFI_ERROR (Status)) { Status = QuiesceC2c0 (Fdt, &DonorApp); }
    if (EFI_ERROR (Status)) { return Status; }
  }
  BOOLEAN WaitForConfig = FALSE;
  for (UINTN I = 0; I < Count; I++) {
    SG2044_PORT *Port = &mPorts[I];
    PCI_ROOT_BRIDGE *Root = &mRoots[I];
    Status = (LargeBar && Root->Segment == 0) ? EFI_SUCCESS : EnablePort (Port, Root, Ram, RangeCount);
    if (EFI_ERROR (Status)) {
      DEBUG ((DEBUG_WARN, "SG2044 PCI segment %u: %r\n", Root->Segment, Status));
      continue;
    }
    Port->ConfigReady = LinkUp (Port);
    WaitForConfig |= Port->ConfigReady;
    UINTN Slot = mHost.Count++;
    if (I != Slot) {
      mPorts[Slot] = *Port;
      mRoots[Slot] = *Root;
    }
    ROOT_PATH *Path = &mPorts[Slot].Path;
    Path->Hid.Header.Type = ACPI_DEVICE_PATH;
    Path->Hid.Header.SubType = ACPI_DP;
    SetDevicePathNodeLength (&Path->Hid.Header, sizeof (Path->Hid));
    Path->Hid.HID = EISA_PNP_ID (0x0a08);
    Path->Hid.UID = Root->Segment;
    SetDevicePathEndNode (&Path->End);
    mRoots[Slot].DevicePath = &Path->Hid.Header;
    mIoBases[Slot] = Port->IoCpu;
  }
  if (!mHost.Count) {
    return EFI_NOT_FOUND;
  }
  // Settle all initially active links in parallel.
  if (WaitForConfig) {
    MicroSecondDelay (CONFIG_DELAY_US);
  }
  mHost.Controller.Revision = 2;
  mHost.Controller.Config = Config;
  mHost.Bridges = mRoots;
  mHost.IoMmioBases = mIoBases;
  EFI_HANDLE Handle = NULL;
  Status = gBS->InstallProtocolInterface (&Handle, &gRuyiPciControllerProtocolGuid,
                                          EFI_NATIVE_INTERFACE, &mHost);
  if (!EFI_ERROR (Status) && LargeBar) {
    MmioAnd32 (DonorApp + SII_LTSSM, ~(UINT32)BIT0);
    CopyMem ((VOID *)Fdt, PendingFdt, FdtTotalSize (PendingFdt));
  }
  if (EFI_ERROR (Status)) {
    for (UINTN I = 0; I < mHost.Count; I++) {
      DisableWindows (&mPorts[I]);
    }
    mHost.Count = 0;
    if (LargeBar && !EFI_ERROR (ReadRoots (Fdt, &Count)) &&
        !EFI_ERROR (QuiesceC2c0 (Fdt, &DonorApp))) {
      for (UINTN I = 0; I < Count; I++) {
        EnablePort (&mPorts[I], &mRoots[I], Ram, RangeCount);
      }
    }
  }
  if (PendingFdt != NULL) { FreePool (PendingFdt); }
  return Status;
}
