/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Library/FdtBoardInfoLib.h>
#include <Library/PlatformCpuInfoLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/Smbios.h>

#define EMIT(Label, Value)  do { Status = Emit (Context, Label, Value); if (EFI_ERROR (Status)) return Status; } while (0)

STATIC
UINT16
GetProcessorSpeedMHz (
  VOID
  )
{
  EFI_SMBIOS_PROTOCOL      *Smbios;
  EFI_SMBIOS_HANDLE        Handle;
  EFI_SMBIOS_TYPE          Type;
  EFI_SMBIOS_TABLE_HEADER  *Record;
  SMBIOS_TABLE_TYPE4       *Processor;
  EFI_STATUS               Status;

  Status = gBS->LocateProtocol (&gEfiSmbiosProtocolGuid, NULL, (VOID **)&Smbios);
  if (EFI_ERROR (Status)) {
    return 0;
  }

  Handle = SMBIOS_HANDLE_PI_RESERVED;
  Type   = SMBIOS_TYPE_PROCESSOR_INFORMATION;
  Status = Smbios->GetNext (Smbios, &Handle, &Type, &Record, NULL);
  if (EFI_ERROR (Status) ||
      (Record->Length < OFFSET_OF (SMBIOS_TABLE_TYPE4, CurrentSpeed) + sizeof (Processor->CurrentSpeed)))
  {
    return 0;
  }

  Processor = (SMBIOS_TABLE_TYPE4 *)Record;
  return Processor->CurrentSpeed;
}

EFI_STATUS
PlatformCpuInfo (
  INFO_EMIT  Emit,
  VOID       *Context
  )
{
  RUYI_BOARD_INFO  Info;
  CHAR16           Text[128];
  UINT16           MHz;
  EFI_STATUS       Status;

  Status = FdtBoardInfoGet (&Info, NULL);

  if (EFI_ERROR (Status)) {
    return Status;
  }

  UnicodeSPrint (Text, sizeof (Text), L"%a", Info.Model);
  EMIT (L"System", Text);
  EMIT (L"Processor", L"SOPHGO SG2044");
  UnicodeSPrint (Text, sizeof (Text), L"%u C920V2", Info.CoreCount);
  EMIT (L"Enabled cores", Text);
  UnicodeSPrint (Text, sizeof (Text), L"%Lu", Info.BootHart);
  EMIT (L"Boot hart", Text);
  MHz = GetProcessorSpeedMHz ();
  if (MHz == 0) {
    UnicodeSPrint (Text, sizeof (Text), L"Unknown");
  } else {
    UnicodeSPrint (Text, sizeof (Text), L"%u MHz", (UINT32)MHz);
  }
  return Emit (Context, L"Core clock", Text);
}
