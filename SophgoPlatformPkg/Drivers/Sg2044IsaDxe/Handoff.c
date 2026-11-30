/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <PiDxe.h>
#include <Guid/EventGroup.h>
#include <Guid/Fdt.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>

STATIC VOID EFIAPI
PublishIsa (EFI_EVENT Event, VOID *Context)
{
  STATIC CONST CHAR8 *CONST Extensions[] = { "zimop", "zcmop", "zvbb" };
  VOID *Original;
  INT32 Length;
  gBS->CloseEvent (Event);
  EFI_STATUS Status = EfiGetSystemConfigurationTable (&gFdtTableGuid, &Original);
  if (EFI_ERROR (Status) || FdtCheckHeader (Original) || FdtTotalSize (Original) > SIZE_1MB) {
    return;
  }
  INT32 Chosen = FdtPathOffset (Original, "/chosen");
  CONST UINT32 *Mode = FdtGetProp (Original, Chosen, "ruyi,rva23u64-mode", &Length);
  if (!Mode || Length != sizeof (*Mode) || Fdt32ToCpu (*Mode) != 2) { return; }

  // Each of the 64 CPU nodes already has a string list. One extra page
  // fits the extra names, property padding and the updated strings block.
  UINTN Pages = EFI_SIZE_TO_PAGES (FdtTotalSize (Original) + EFI_PAGE_SIZE);
  EFI_PHYSICAL_ADDRESS Address;
  Status = gBS->AllocatePages (AllocateAnyPages, EfiACPIReclaimMemory, Pages, &Address);
  if (EFI_ERROR (Status)) { goto Error; }
  VOID *Tree = (VOID *)(UINTN)Address;
  Status = EFI_COMPROMISED_DATA;
  if (FdtOpenInto (Original, Tree, EFI_PAGES_TO_SIZE (Pages)) ||
      FdtDelProp (Tree, Chosen, "ruyi,rva23u64-mode")) { goto Free; }
  INT32 Cpus = FdtPathOffset (Tree, "/cpus"), Cpu;
  if (Cpus < 0) { goto Free; }
  FdtForEachSubnode (Cpu, Tree, Cpus) {
    CONST CHAR8 *Type = FdtGetProp (Tree, Cpu, "device_type", &Length);
    if (!Type || Length != sizeof ("cpu") || CompareMem (Type, "cpu", sizeof ("cpu"))) { continue; }
    if (!FdtGetProp (Tree, Cpu, "riscv,isa-extensions", &Length)) { goto Free; }
    for (UINTN I = 0; I < ARRAY_SIZE (Extensions); I++) {
      if (FdtStringListSearch (Tree, Cpu, "riscv,isa-extensions", Extensions[I]) < 0 &&
          FdtAppendProp (Tree, Cpu, "riscv,isa-extensions", Extensions[I], AsciiStrSize (Extensions[I]))) {
        goto Free;
      }
    }
  }
  Status = gBS->InstallConfigurationTable (&gFdtTableGuid, Tree);
  if (!EFI_ERROR (Status)) { return; }
Free:
  gBS->FreePages (Address, Pages);
Error:
  DEBUG ((DEBUG_ERROR, "SG2044 ISA handoff: %r\n", Status));
}

EFI_STATUS EFIAPI
Sg2044IsaEntry (EFI_HANDLE Image, EFI_SYSTEM_TABLE *SystemTable)
{
  EFI_EVENT Event;
  return gBS->CreateEventEx (EVT_NOTIFY_SIGNAL, TPL_CALLBACK, PublishIsa, NULL,
                             &gEfiEventReadyToBootGuid, &Event);
}
