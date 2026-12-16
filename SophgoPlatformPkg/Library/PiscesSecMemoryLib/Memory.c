/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiPei.h>
#include <Guid/FdtHob.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>

// Pisces has a 256 GiB DDR aperture per socket. The Linux Sv39 linear map
// covers the first 128 GiB. Keep boot allocations, including the EFI stub's
// kernel, initrd and DT, in that range. Peer DDR aliases socket 0 under an
// Sv39 identity mapping. The physical DT describes OS memory on both sockets.
#define PISCES_BOOT_RAM_LIMIT   BIT37
#define PISCES_SOCKET_DDR_SIZE  BIT38
#define PISCES_SOCKET_STRIDE    BIT39

STATIC VOID
LimitDdrHob (EFI_HOB_GENERIC_HEADER *Header, UINT64 Start, UINT64 *Size)
{
  if (Start < PISCES_BOOT_RAM_LIMIT) {
    if (*Size > PISCES_BOOT_RAM_LIMIT - Start && *Size <= PISCES_SOCKET_DDR_SIZE - Start) {
      *Size = PISCES_BOOT_RAM_LIMIT - Start;
    }
  } else if ((Start < PISCES_SOCKET_DDR_SIZE && *Size <= PISCES_SOCKET_DDR_SIZE - Start) ||
             (Start >= PISCES_SOCKET_STRIDE && Start < PISCES_SOCKET_STRIDE + PISCES_SOCKET_DDR_SIZE &&
              *Size <= PISCES_SOCKET_STRIDE + PISCES_SOCKET_DDR_SIZE - Start)) {
    Header->HobType = EFI_HOB_TYPE_UNUSED;
  }
}

EFI_STATUS EFIAPI
PiscesLimitDxeMemory (VOID)
{
  VOID *GuidHob = GetFirstGuidHob (&gFdtHobGuid);
  if (GuidHob == NULL || GET_GUID_HOB_DATA_SIZE (GuidHob) < sizeof (UINT64)) {
    return EFI_SUCCESS;
  }
  CONST VOID *Fdt = (CONST VOID *)(UINTN)*(CONST UINT64 *)GET_GUID_HOB_DATA (GuidHob);
  if (Fdt == NULL || FdtCheckHeader (Fdt) ||
      FdtStringListSearch (Fdt, 0, "compatible", "sophgo,sg2042-pisces") < 0) {
    return EFI_SUCCESS;
  }

  EFI_PEI_HOB_POINTERS Hob;
  for (Hob.Raw = GetHobList (); !END_OF_HOB_LIST (Hob); Hob.Raw = GET_NEXT_HOB (Hob)) {
    if (Hob.Header->HobType == EFI_HOB_TYPE_RESOURCE_DESCRIPTOR &&
        Hob.ResourceDescriptor->ResourceType == EFI_RESOURCE_SYSTEM_MEMORY) {
      LimitDdrHob (Hob.Header, Hob.ResourceDescriptor->PhysicalStart, &Hob.ResourceDescriptor->ResourceLength);
    } else if (Hob.Header->HobType == EFI_HOB_TYPE_MEMORY_ALLOCATION) {
      LimitDdrHob (Hob.Header, Hob.MemoryAllocation->AllocDescriptor.MemoryBaseAddress,
                   &Hob.MemoryAllocation->AllocDescriptor.MemoryLength);
    }
  }
  return EFI_SUCCESS;
}
