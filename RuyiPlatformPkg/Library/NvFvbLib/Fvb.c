/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Guid/SystemNvDataGuid.h>
#include <Guid/VariableFormat.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/NvFvbLib.h>

#define SIGNATURE   SIGNATURE_32 ('K', '3', 'N', 'V')
#define ATTRIBUTES  (EFI_FVB2_READ_ENABLED_CAP | EFI_FVB2_READ_STATUS |\
                    EFI_FVB2_WRITE_ENABLED_CAP | EFI_FVB2_WRITE_DISABLED_CAP | EFI_FVB2_WRITE_STATUS | \
                    EFI_FVB2_MEMORY_MAPPED | EFI_FVB2_STICKY_WRITE | \
                    EFI_FVB2_ERASE_POLARITY)

typedef struct {
  EFI_FIRMWARE_VOLUME_HEADER    Header;
  EFI_FV_BLOCK_MAP_ENTRY        Terminator;
  VARIABLE_STORE_HEADER         Variables;
} INITIAL_HEADER;

STATIC NV_FVB *
Instance (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol
  )
{
  if (!Protocol) {
    return NULL;
  }

  NV_FVB  *F = BASE_CR (Protocol, NV_FVB, Protocol);

  return F->Signature == SIGNATURE ? F : NULL;
}

STATIC EFI_STATUS EFIAPI
Attributes (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol,
  EFI_FVB_ATTRIBUTES_2                       *Value
  )
{
  NV_FVB  *F = Instance (Protocol);

  if (!F || !Value) {
    return EFI_INVALID_PARAMETER;
  }

  *Value = F->Attributes;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
SetAttributes (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol,
  EFI_FVB_ATTRIBUTES_2                       *Value
  )
{
  NV_FVB  *F = Instance (Protocol);

  if (!F || !Value) {
    return EFI_INVALID_PARAMETER;
  }

  if ((*Value ^ F->Attributes) & ~EFI_FVB2_WRITE_STATUS) {
    return EFI_INVALID_PARAMETER;
  }

  if (F->WriteLocked && (*Value & EFI_FVB2_WRITE_STATUS)) {
    return EFI_WRITE_PROTECTED;
  }

  if (F->Busy) {
    return EFI_NOT_READY;
  }

  F->Attributes = *Value;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Physical (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol,
  EFI_PHYSICAL_ADDRESS                       *Address
  )
{
  NV_FVB  *F = Instance (Protocol);

  if (!F || !Address) {
    return EFI_INVALID_PARAMETER;
  }

  *Address = F->Physical;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
BlockSize (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol,
  EFI_LBA                                    Lba,
  UINTN                                      *Size,
  UINTN                                      *Count
  )
{
  NV_FVB *F = Instance (Protocol);
  if (!F || !Size || !Count || (Lba >= F->Blocks)) {
    return EFI_INVALID_PARAMETER;
  }

  *Size  = NV_BLOCK_SIZE;
  *Count = F->Blocks - (UINTN)Lba;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
Refresh (
  NV_FVB  *F,
  UINT32  Offset,
  UINTN   Bytes
  );

/* Reload the mirror after the flash reported EFI_NOT_READY. */
STATIC EFI_STATUS
Resync (
  NV_FVB  *F
  )
{
  if (!F->Stale) {
    return EFI_SUCCESS;
  }

  for (UINT32 Lba = 0; Lba < F->Blocks; Lba++) {
    EFI_STATUS  Status = Refresh (F, Lba * NV_BLOCK_SIZE, NV_BLOCK_SIZE);

    if (EFI_ERROR (Status)) {
      return Status;
    }
  }

  F->Stale = FALSE;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
Range (
  NV_FVB   *F,
  EFI_LBA  Lba,
  UINTN    Offset,
  UINTN    *Bytes,
  VOID     *Buffer
  )
{
  if (!F || !Bytes || !Buffer || (Lba >= F->Blocks) ||
      (Offset >= NV_BLOCK_SIZE))
  {
    return EFI_INVALID_PARAMETER;
  }

  if (F->Faulted) {
    return EFI_DEVICE_ERROR;
  }

  if (F->Busy) {
    return EFI_NOT_READY;
  }

  EFI_STATUS  Status = Resync (F);

  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (*Bytes > NV_BLOCK_SIZE - Offset) {
    *Bytes = NV_BLOCK_SIZE - Offset;
    return EFI_BAD_BUFFER_SIZE;
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Read (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol,
  EFI_LBA                                    Lba,
  UINTN                                      Offset,
  UINTN                                      *Bytes,
  UINT8                                      *Buffer
  )
{
  NV_FVB      *F     = Instance (Protocol);
  EFI_STATUS  Status = Range (F, Lba, Offset, Bytes, Buffer);

  if (EFI_ERROR (Status) && (Status != EFI_BAD_BUFFER_SIZE)) {
    return Status;
  }

  CopyMem (Buffer, F->Mirror + Lba * NV_BLOCK_SIZE + Offset, *Bytes);
  return Status;
}

STATIC EFI_STATUS
Refresh (
  NV_FVB  *F,
  UINT32  Offset,
  UINTN   Bytes
  )
{
  EFI_STATUS  Status = F->Flash.Read (
                                  F->Flash.Context,
                                  F->FlashOffset + Offset,
                                  Bytes,
                                  F->Scratch
                                  );

  if (EFI_ERROR (Status)) {
    /* EFI_NOT_READY reports that the flash was not accessed. */
    if (Status == EFI_NOT_READY) {
      F->Stale = TRUE;
    } else {
      F->Faulted = TRUE;
    }

    return Status;
  }

  CopyMem (F->Mirror + Offset, F->Scratch, Bytes);
  return EFI_SUCCESS;
}

STATIC EFI_STATUS EFIAPI
Write (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol,
  EFI_LBA                                    Lba,
  UINTN                                      Offset,
  UINTN                                      *Bytes,
  UINT8                                      *Buffer
  )
{
  NV_FVB      *F       = Instance (Protocol);
  EFI_STATUS  Boundary = Range (F, Lba, Offset, Bytes, Buffer);

  if (EFI_ERROR (Boundary) && (Boundary != EFI_BAD_BUFFER_SIZE)) {
    return Boundary;
  }

  UINT32  Position = (UINT32)(Lba * NV_BLOCK_SIZE + Offset);
  UINTN   Size     = *Bytes;

  *Bytes = 0;
  if (!(F->Attributes & EFI_FVB2_WRITE_STATUS)) {
    return EFI_WRITE_PROTECTED;
  }

  for (UINTN I = 0; I < Size; I++) {
    if ((Buffer[I] & F->Mirror[Position + I]) != Buffer[I]) {
      return EFI_WRITE_PROTECTED;
    }
  }

  if (!Size) {
    return Boundary;
  }

  /* Input may point into the mirror. Keep an independent expected value
     while refreshing actual hardware contents after programming. */
  CopyMem (F->Expected, Buffer, Size);
  F->Busy = TRUE;
  EFI_STATUS  Status = F->Flash.Program (
                                  F->Flash.Context,
                                  F->FlashOffset + Position,
                                  Size,
                                  F->Expected
                                  );
  EFI_STATUS  Verify = Refresh (F, Position, Size);

  F->Busy = FALSE;
  if (EFI_ERROR (Status) || EFI_ERROR (Verify)) {
    return EFI_ERROR (Status) ? Status : Verify;
  }

  if (CompareMem (F->Mirror + Position, F->Expected, Size)) {
    return EFI_DEVICE_ERROR;
  }

  *Bytes = Size;
  return Boundary;
}

STATIC EFI_STATUS EFIAPI
Erase (
  CONST EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL  *Protocol,
  ...
  )
{
  NV_FVB   *F = Instance (Protocol);
  VA_LIST  Args;

  if (!F) {
    return EFI_INVALID_PARAMETER;
  }

  if (F->Faulted || F->Busy) {
    return F->Faulted ? EFI_DEVICE_ERROR : EFI_NOT_READY;
  }

  EFI_STATUS  Status = Resync (F);

  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (!(F->Attributes & EFI_FVB2_WRITE_STATUS)) {
    return EFI_WRITE_PROTECTED;
  }

  /* PI requires validating the entire tuple list before the first erase. */
  VA_START (Args, Protocol);
  while (TRUE) {
    EFI_LBA  Lba = VA_ARG (Args, EFI_LBA);

    if (Lba == EFI_LBA_LIST_TERMINATOR) {
      break;
    }

    UINTN  Count = VA_ARG (Args, UINTN);

    if (!Count || (Lba >= F->Blocks) || (Count > F->Blocks - Lba)) {
      VA_END (Args);
      return EFI_INVALID_PARAMETER;
    }
  }

  VA_END (Args);
  F->Busy = TRUE;
  Status   = EFI_SUCCESS;

  VA_START (Args, Protocol);
  while (TRUE) {
    EFI_LBA  Lba = VA_ARG (Args, EFI_LBA);

    if (Lba == EFI_LBA_LIST_TERMINATOR) {
      break;
    }

    UINTN  Count = VA_ARG (Args, UINTN);

    for (UINTN I = 0; I < Count; I++) {
      UINT32  Position = (UINT32)((Lba + I) * NV_BLOCK_SIZE);

      Status = F->Flash.Erase (
                          F->Flash.Context,
                          F->FlashOffset + Position
                          );
      EFI_STATUS  Verify = Refresh (F, Position, NV_BLOCK_SIZE);

      if (EFI_ERROR (Status) || EFI_ERROR (Verify)) {
        Status = EFI_ERROR (Status) ? Status : Verify;
        goto Done;
      }

      for (UINTN Byte = 0; Byte < NV_BLOCK_SIZE; Byte++) {
        if (F->Scratch[Byte] != 0xff) {
          Status = EFI_DEVICE_ERROR;
          goto Done;
        }
      }
    }
  }

Done:
  VA_END (Args);
  F->Busy = FALSE;
  return Status;
}

STATIC BOOLEAN
ValidHeader (
  CONST UINT8 *Mirror, CONST NV_FVB_LAYOUT *Layout, UINT32 TotalSize
  )
{
  CONST EFI_FIRMWARE_VOLUME_HEADER  *H = (CONST VOID *)Mirror;
  CONST VARIABLE_STORE_HEADER       *V;

  if ((H->Signature != EFI_FVH_SIGNATURE) ||
      (H->Revision != EFI_FVH_REVISION) || (H->FvLength != TotalSize) ||
      (H->HeaderLength != OFFSET_OF (INITIAL_HEADER, Variables)) ||
      !CompareGuid (&H->FileSystemGuid, &gEfiSystemNvDataFvGuid) ||
      ((H->Attributes != ATTRIBUTES) &&
       (H->Attributes != (ATTRIBUTES & ~EFI_FVB2_WRITE_DISABLED_CAP)) &&
       !(Layout->VendorHeader && H->Attributes == 0x4feff)) ||
      (H->BlockMap[0].NumBlocks != TotalSize / NV_BLOCK_SIZE) ||
      (H->BlockMap[0].Length != NV_BLOCK_SIZE) ||
      H->BlockMap[1].NumBlocks || H->BlockMap[1].Length ||
      CalculateSum16 ((CONST UINT16 *)Mirror, H->HeaderLength))
  {
    return FALSE;
  }

  V = (CONST VOID *)(Mirror + H->HeaderLength);
  return (CompareGuid (&V->Signature, &gEfiAuthenticatedVariableGuid) ||
          (Layout->VendorHeader && CompareGuid (&V->Signature, &gEfiVariableGuid))) &&
         V->Size == Layout->VariableSize - H->HeaderLength &&
         V->Format == VARIABLE_STORE_FORMATTED &&
         V->State == VARIABLE_STORE_HEALTHY;
}

// A reclaim of the variable FV may lose the primary header after its
// complete replacement is durable in the spare block. Only delegate this
// exact transaction to FTW; a stale spare must not replace a damaged store.
BOOLEAN
NvFvbHasPendingReclaim (CONST NV_FVB *F, CONST NV_FVB_LAYOUT *Layout)
{
  UINTN SpareOffset = Layout->VariableSize + Layout->WorkingSize;
  CONST UINT8 *Work = F->Mirror + Layout->VariableSize;
  EFI_FAULT_TOLERANT_WORKING_BLOCK_HEADER Header;
  if (Layout->SpareSize < Layout->VariableSize ||
      !ValidHeader (F->Mirror + SpareOffset, Layout, F->Blocks * NV_BLOCK_SIZE)) {
    return FALSE;
  }
  CopyMem (&Header, Work, sizeof (Header));
  if (!CompareGuid (&Header.Signature, &gEdkiiWorkingBlockSignatureGuid) ||
      Header.WorkingBlockValid != FTW_VALID_STATE || Header.WorkingBlockInvalid != FTW_INVALID_STATE ||
      Header.WriteQueueSize != Layout->WorkingSize - sizeof (Header)) {
    return FALSE;
  }
  UINT32 Crc = Header.Crc;
  Header.Crc = MAX_UINT32;
  Header.WorkingBlockValid = FTW_INVALID_STATE;
  if (CalculateCrc32 (&Header, sizeof (Header)) != Crc) { return FALSE; }
  UINTN Pos = sizeof (Header);
  while (Layout->WorkingSize - Pos >= sizeof (EFI_FAULT_TOLERANT_WRITE_HEADER)) {
    EFI_FAULT_TOLERANT_WRITE_HEADER Write;
    CopyMem (&Write, Work + Pos, sizeof (Write));
    Pos += sizeof (Write);
    if (Write.HeaderAllocated != FTW_VALID_STATE || Write.WritesAllocated != FTW_VALID_STATE ||
        !Write.NumberOfWrites || Write.PrivateDataSize > Layout->WorkingSize - Pos) {
      return FALSE;
    }
    UINTN Stride = sizeof (EFI_FAULT_TOLERANT_WRITE_RECORD) + (UINTN)Write.PrivateDataSize;
    if (Write.NumberOfWrites > (Layout->WorkingSize - Pos) / Stride) { return FALSE; }
    if (Write.Complete == FTW_VALID_STATE) {
      Pos += (UINTN)Write.NumberOfWrites * Stride;
      continue;
    }
    EFI_FAULT_TOLERANT_WRITE_RECORD Record;
    CopyMem (&Record, Work + Pos, sizeof (Record));
    return Write.NumberOfWrites == 1 && Write.PrivateDataSize == 0 &&
           Record.BootBlockUpdate == FTW_INVALID_STATE && Record.SpareComplete == FTW_VALID_STATE &&
           Record.DestinationComplete == FTW_INVALID_STATE && Record.Lba == 0 &&
           Record.RelativeOffset == -(INT64)SpareOffset && Record.Offset < Layout->VariableSize &&
           Record.Length > 0 && Record.Length <= Layout->VariableSize - Record.Offset;
  }
  return FALSE;
}

EFI_STATUS
NvFvbInitializeLayout (
  NV_FVB              *F,
  VOID                *Mirror,
  CONST NV_FLASH_OPS  *Flash,
  UINT32              FlashOffset,
  CONST NV_FVB_LAYOUT *Layout
  )
{
  if (!Layout) { return EFI_INVALID_PARAMETER; }
  UINT64 Total = (UINT64)Layout->VariableSize + Layout->WorkingSize + Layout->SpareSize;
  if (Total > MAX_UINT32 || !Layout->VariableSize || !Layout->WorkingSize || !Layout->SpareSize ||
      ((Layout->VariableSize | Layout->WorkingSize | Layout->SpareSize) % NV_BLOCK_SIZE)) {
    return EFI_INVALID_PARAMETER;
  }
  UINT32 TotalSize = (UINT32)Total;
  if (!F || !Mirror || !Flash || !Flash->Read || !Flash->Program ||
      !Flash->Erase || ((UINTN)Mirror & EFI_PAGE_MASK) ||
      (FlashOffset % NV_BLOCK_SIZE) || (FlashOffset > MAX_UINT32 - TotalSize))
  {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (F, sizeof (*F));
  F->Signature   = SIGNATURE;
  F->Mirror      = Mirror;
  F->Physical    = (EFI_PHYSICAL_ADDRESS)(UINTN)Mirror;
  F->Flash       = *Flash;
  F->FlashOffset = FlashOffset;
  F->Blocks = TotalSize / NV_BLOCK_SIZE;
  F->Attributes  = ATTRIBUTES;
  F->Protocol    = (EFI_FIRMWARE_VOLUME_BLOCK2_PROTOCOL) {
    Attributes, SetAttributes, Physical, BlockSize, Read, Write, Erase, NULL
  };
  EFI_STATUS  Status = Flash->Read (
                                Flash->Context,
                                FlashOffset,
                                TotalSize,
                                Mirror
                                );

  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (ValidHeader (Mirror, Layout, TotalSize)) {
    return EFI_SUCCESS;
  }

  for (UINTN I = 0; I < TotalSize; I++) {
    if (((UINT8 *)Mirror)[I] != 0xff) {
      return EFI_VOLUME_CORRUPTED;
    }
  }

  INITIAL_HEADER  Initial;

  ZeroMem (&Initial, sizeof (Initial));
  CopyGuid (&Initial.Header.FileSystemGuid, &gEfiSystemNvDataFvGuid);
  Initial.Header.FvLength              = TotalSize;
  Initial.Header.Signature             = EFI_FVH_SIGNATURE;
  Initial.Header.Attributes            = Layout->VendorHeader ? 0x4feff : ATTRIBUTES;
  Initial.Header.HeaderLength          = OFFSET_OF (INITIAL_HEADER, Variables);
  Initial.Header.Revision              = EFI_FVH_REVISION;
  Initial.Header.BlockMap[0].NumBlocks = F->Blocks;
  Initial.Header.BlockMap[0].Length    = NV_BLOCK_SIZE;
  Initial.Header.Checksum              = CalculateCheckSum16 (
                                           (UINT16 *)&Initial,
                                           Initial.Header.HeaderLength
                                           );
  CopyGuid (&Initial.Variables.Signature, Layout->VendorHeader ? &gEfiVariableGuid : &gEfiAuthenticatedVariableGuid);
  Initial.Variables.Size   = Layout->VariableSize - Initial.Header.HeaderLength;
  Initial.Variables.Format = VARIABLE_STORE_FORMATTED;
  Initial.Variables.State  = VARIABLE_STORE_HEALTHY;
  UINTN  Bytes = OFFSET_OF (INITIAL_HEADER, Variables) +
                 sizeof (Initial.Variables);

  Status = Write (&F->Protocol, 0, 0, &Bytes, (UINT8 *)&Initial);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  if (!ValidHeader (Mirror, Layout, TotalSize)) {
    return EFI_DEVICE_ERROR;
  }

  if (Layout->VendorHeader) {
    return EFI_SUCCESS;
  }

  // Match FaultTolerantWriteDxe's CRC over the header with erased CRC and state bits.
  EFI_FAULT_TOLERANT_WORKING_BLOCK_HEADER  Work;

  SetMem (&Work, sizeof (Work), 0xff);
  CopyGuid (&Work.Signature, &gEdkiiWorkingBlockSignatureGuid);
  Work.WriteQueueSize    = Layout->WorkingSize - sizeof (Work);
  Work.Crc               = CalculateCrc32 (&Work, sizeof (Work));
  Work.WorkingBlockValid = FTW_VALID_STATE;

  Bytes = sizeof (Work);
  return Write (&F->Protocol, Layout->VariableSize / NV_BLOCK_SIZE, 0, &Bytes, (UINT8 *)&Work);
}

EFI_STATUS
NvFvbInitialize (
  NV_FVB *F, VOID *Mirror, CONST NV_FLASH_OPS *Flash, UINT32 FlashOffset
  )
{
  STATIC CONST NV_FVB_LAYOUT Layout = NV_DEFAULT_LAYOUT;
  return NvFvbInitializeLayout (F, Mirror, Flash, FlashOffset, &Layout);
}
