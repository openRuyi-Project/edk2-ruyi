/** SPDX-License-Identifier: BSD-2-Clause-Patent */

/* DWMAC 5.40a descriptor/register reference: BSD SpacemiT DwEqosDxeUtil.
 * Copyright (c) 2025, Spacemit Corporation. All rights reserved.
 * Buffer/cache lifetime is provided by the independent platform DmaLib.
 */
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DmaLib.h>
#include <Library/DebugLib.h>
#include <Library/IoLib.h>
#include <Library/EqosDmaLib.h>
#include <Library/TimerLib.h>

#define OWN                  BIT31
#define FIRST                BIT29
#define LAST                 BIT28
#define ERROR                BIT15
#define TX_OFFSET            0U
#define RX_OFFSET            (EQOS_TX * sizeof (EQOS_DESC))
#define TX_BYTES             ALIGN_VALUE ((EQOS_TX + EQOS_RX) * sizeof (EQOS_DESC), 64)
#define RX_BYTES             (TX_BYTES + EQOS_TX * EQOS_FRAME_BYTES)
#define TOTAL_BYTES          (RX_BYTES + EQOS_RX * EQOS_FRAME_BYTES)
#define RESET_TIMEOUT_US     500000
#define DRAIN_TIMEOUT_US     50000
#define MTL_TXQ_DEBUG        0xd08
#define MTL_TXQ_TRCSTS_MASK  (3U << 1)
#define MTL_TXQ_TRCSTS_READ  BIT1
#define MTL_TXQ_NOT_EMPTY    BIT4
#define MTL_RXQ_DEBUG        0xd38
#define MTL_RXQ_BUSY_MASK    ((0x777fU << 16) | (3U << 4))

#include "Registers.h"

STATIC EFI_PHYSICAL_ADDRESS
Address (
  EQOS_DMA  *D,
  CONST VOID   *P
  )
{
  return D->Bus + ((UINTN)P - (UINTN)D->Allocation);
}

STATIC EFI_STATUS
Wait (
  UINTN   Register,
  UINT32  Mask,
  UINT32  Expected,
  UINTN   TimeoutUs
  )
{
  for (UINTN Elapsed = 0; Elapsed <= TimeoutUs; Elapsed += 10) {
    if ((MmioRead32 (Register) & Mask) == Expected) {
      return EFI_SUCCESS;
    }

    if (Elapsed < TimeoutUs) {
      MicroSecondDelay (10);
    }
  }

  return EFI_TIMEOUT;
}

VOID
EqosMacAddress (
  EQOS_PORT  *P,
  CONST UINT8   *Mac
  )
{
  MmioWrite32 (P->Base + MAC_ADDRESS0_HIGH, Mac[4] | ((UINT32)Mac[5] << 8) | MAC_ADDRESS_ENABLE);
  MmioWrite32 (P->Base + MAC_ADDRESS0_LOW, Mac[0] | ((UINT32)Mac[1] << 8) | ((UINT32)Mac[2] << 16) | ((UINT32)Mac[3] << 24));
}

VOID
EqosSpeed (
  EQOS_PORT  *P,
  UINT32        Speed,
  BOOLEAN       Full
  )
{
  UINT32  Set = Full ? MAC_CONFIG_FULL_DUPLEX : 0;

  if (Speed != 1000) {
    Set |= MAC_CONFIG_MII_PORT;
  }

  if (Speed == 100) {
    Set |= MAC_CONFIG_FAST_ETHERNET;
  }

  MmioAndThenOr32 (P->Base + MAC_CONFIG, ~(MAC_CONFIG_FULL_DUPLEX | MAC_CONFIG_FAST_ETHERNET | MAC_CONFIG_MII_PORT), Set);
}

STATIC VOID
RxReturn (
  EQOS_DMA  *D,
  UINTN        Index
  )
{
  EFI_PHYSICAL_ADDRESS  Buffer = Address (D, D->RxBytes + Index * EQOS_FRAME_BYTES);

  D->Rx[Index].Word[0] = (UINT32)Buffer;
  D->Rx[Index].Word[1] = (UINT32)(Buffer >> 32);
  D->Rx[Index].Word[2] = 0;
  MemoryFence ();
  D->Rx[Index].Word[3] = OWN | RX_DESCRIPTOR_BUFFER1_VALID;
  MemoryFence ();
  MmioWrite32 (D->Port->Base + DMA_RX_TAIL, (UINT32)Address (D, &D->Rx[Index]));
}

EFI_STATUS
EqosDmaStart (
  EQOS_DMA   *D,
  EQOS_PORT  *P,
  CONST UINT8   *Mac
  )
{
  if (!D || !P || !Mac || !P->PhyConfigured || P->Faulted || D->Allocation || D->Running) {
    return EFI_NOT_READY;
  }

  if ((P->AddressBits != 40) && (P->AddressBits != 48)) {
    return EFI_UNSUPPORTED;
  }

  ZeroMem (D, sizeof (*D));
  D->Port  = P;
  D->Pages = EFI_SIZE_TO_PAGES (TOTAL_BYTES);
  EFI_STATUS  Status = DmaAllocateBuffer (EfiBootServicesData, D->Pages, &D->Allocation);

  if (EFI_ERROR (Status)) {
    return Status;
  }

  UINTN  Bytes = EFI_PAGES_TO_SIZE (D->Pages);

  Status = DmaMap (MapOperationBusMasterCommonBuffer, D->Allocation, &Bytes, &D->Bus, &D->Mapping);
  if (EFI_ERROR (Status)) {
    EqosDmaFree (D);
    return Status;
  }

  if ((Bytes != EFI_PAGES_TO_SIZE (D->Pages)) || (D->Bus > (1ULL << P->AddressBits) - Bytes) ||
      (D->Bus & 63) || ((D->Bus >> 32) != ((D->Bus + TX_BYTES - 1) >> 32)))
  {
    EqosDmaFree (D);
    return EFI_UNSUPPORTED;
  }

  ZeroMem (D->Allocation, Bytes);
  D->Tx      = (VOID *)((UINT8 *)D->Allocation + TX_OFFSET);
  D->Rx      = (VOID *)((UINT8 *)D->Allocation + RX_OFFSET);
  D->TxBytes = (UINT8 *)D->Allocation + TX_BYTES;
  D->RxBytes = (UINT8 *)D->Allocation + RX_BYTES;
  // No DMA start bit or device pointer is written until buffers are usable.
  MmioOr32 (P->Base + DMA_MODE, DMA_SOFT_RESET);
  // RTL8211F link-down power saving can pause RXC for hundreds of ms.
  Status = Wait (P->Base + DMA_MODE, DMA_SOFT_RESET, 0, RESET_TIMEOUT_US);
  if (EFI_ERROR (Status)) {
    D->Faulted = TRUE;
    return Status;
  }

  UINT32  Features = MmioRead32 (P->Base + MAC_HW_FEATURE1);
  UINT32 TxCode = (Features >> MAC_TX_FIFO_SHIFT) & MAC_FIFO_SIZE_MASK;
  UINT32 RxCode = Features & MAC_FIFO_SIZE_MASK;
  // FIFO capacity is 128 << code bytes. MTL takes 256-byte units minus one.
  UINT32 TxSize = TxCode ? (1U << (TxCode - 1)) - 1 : MAX_UINT32;
  UINT32 RxSize = RxCode ? (1U << (RxCode - 1)) - 1 : MAX_UINT32;

  if (TxSize > (MTL_TXQ_SIZE_MASK >> MTL_TXQ_SIZE_SHIFT) || RxSize > (MTL_RXQ_SIZE_MASK >> MTL_RXQ_SIZE_SHIFT)) {
    EqosDmaFree (D);
    return EFI_UNSUPPORTED;
  }

  MmioAndThenOr32 (
    P->Base + MTL_TXQ_OPERATION,
    ~(MTL_TXQ_SIZE_MASK | MTL_TXQ_ENABLE_MASK),
    (TxSize << MTL_TXQ_SIZE_SHIFT) | MTL_TXQ_ENABLE | MTL_TXQ_STORE_FORWARD
    );
  MmioAndThenOr32 (P->Base + MTL_RXQ_OPERATION, ~MTL_RXQ_SIZE_MASK, (RxSize << MTL_RXQ_SIZE_SHIFT) | MTL_RXQ_STORE_FORWARD);
  MmioAndThenOr32 (P->Base + MAC_RXQ_CONTROL0, ~MAC_RXQ_ENABLE_MASK, MAC_RXQ_DCB_ENABLE);
  MmioAndThenOr32 (P->Base + DMA_CHANNEL_CONTROL, ~DMA_DESCRIPTOR_SKIP_MASK, DMA_PBL_X8); // Contiguous 16-byte UC descriptors, DSL=0.
  MmioAndThenOr32 (P->Base + DMA_TX_CONTROL, ~DMA_PBL_MASK, (DMA_BURST_LENGTH << DMA_PBL_SHIFT) | DMA_TX_SECOND_PACKET);
  MmioAndThenOr32 (
    P->Base + DMA_RX_CONTROL,
    ~(DMA_PBL_MASK | DMA_RX_BUFFER_MASK),
    (DMA_BURST_LENGTH << DMA_PBL_SHIFT) | (EQOS_FRAME_BYTES << DMA_RX_BUFFER_SHIFT)
    );
  MmioWrite32 (P->Base + DMA_SYSBUS_MODE, P->DmaBusMode);
  MmioWrite32 (P->Base + DMA_INTERRUPT_ENABLE, 0); // Firmware polls; do not enable an unowned IRQ route.
  MmioOr32 (P->Base + MAC_CONFIG, MAC_CONFIG_CRC_TYPE | MAC_CONFIG_AUTO_PAD_CRC);
  EqosMacAddress (P, Mac);
  EFI_PHYSICAL_ADDRESS  Tx = Address (D, D->Tx), Rx = Address (D, D->Rx);

  MmioWrite32 (P->Base + DMA_TX_DESC_HIGH, (UINT32)(Tx >> 32));
  MmioWrite32 (P->Base + DMA_TX_DESC_LOW, (UINT32)Tx);
  MmioWrite32 (P->Base + DMA_RX_DESC_HIGH, (UINT32)(Rx >> 32));
  MmioWrite32 (P->Base + DMA_RX_DESC_LOW, (UINT32)Rx);
  MmioWrite32 (P->Base + DMA_TX_RING_LENGTH, EQOS_TX - 1);
  MmioWrite32 (P->Base + DMA_RX_RING_LENGTH, EQOS_RX - 1);
  for (UINTN I = 0; I < EQOS_RX; I++) {
    RxReturn (D, I);
  }

  MemoryFence ();
  MmioOr32 (P->Base + DMA_TX_CONTROL, DMA_START);
  MmioOr32 (P->Base + DMA_RX_CONTROL, DMA_START);
  MmioOr32 (P->Base + MAC_CONFIG, MAC_CONFIG_RECEIVE | MAC_CONFIG_TRANSMIT);
  D->Running = TRUE;
  return EFI_SUCCESS;
}

EFI_STATUS
EqosDmaStop (
  EQOS_DMA  *D
  )
{
  if (!D || !D->Port) {
    return EFI_INVALID_PARAMETER;
  }

  EQOS_PORT  *P = D->Port;

  if (!D->Running && !D->Faulted) {
    return EFI_SUCCESS;
  }

  MmioAnd32 (P->Base + DMA_TX_CONTROL, ~DMA_START);
  EFI_STATUS  Status = EFI_TIMEOUT;

  for (UINTN Us = 0; Us <= DRAIN_TIMEOUT_US; Us += 10) {
    UINT32  Debug = MmioRead32 (P->Base + MTL_TXQ_DEBUG);

    // TRCSTS=1 reads packet data. Waiting/writing TX status is also
    // quiescent once TXQSTS reports an empty queue.
    if (((Debug & MTL_TXQ_TRCSTS_MASK) != MTL_TXQ_TRCSTS_READ) &&
        !(Debug & MTL_TXQ_NOT_EMPTY))
    {
      Status = EFI_SUCCESS;
      break;
    }

    if (Us < DRAIN_TIMEOUT_US) {
      MicroSecondDelay (10);
    }
  }

  MmioAnd32 (P->Base + MAC_CONFIG, ~(MAC_CONFIG_RECEIVE | MAC_CONFIG_TRANSMIT));
  if (!EFI_ERROR (Status)) {
    Status = EFI_TIMEOUT;
    for (UINTN Us = 0; Us <= DRAIN_TIMEOUT_US; Us += 10) {
      if (!(MmioRead32 (P->Base + MTL_RXQ_DEBUG) & MTL_RXQ_BUSY_MASK)) {
        Status = EFI_SUCCESS;
        break;
      }

      // With MAC receive off, recycle completed descriptors to drain
      // queued packets even when the SNP consumer has stopped.
      for (UINTN Index = 0; Index < EQOS_RX; Index++) {
        if (!(D->Rx[Index].Word[3] & OWN)) {
          RxReturn (D, Index);
        }
      }

      if (Us < DRAIN_TIMEOUT_US) {
        MicroSecondDelay (10);
      }
    }
  }

  MmioAnd32 (P->Base + DMA_RX_CONTROL, ~DMA_START);
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_WARN, "EQoS: queues did not drain; resetting DMA\n"));
  }

  // Reset also flushes queued packets if graceful draining timed out.
  // Keep buffers quarantined unless the controller confirms completion.
  MmioOr32 (P->Base + DMA_MODE, DMA_SOFT_RESET);
  Status = Wait (P->Base + DMA_MODE, DMA_SOFT_RESET, 0, RESET_TIMEOUT_US);

  if (EFI_ERROR (Status)) {
    D->Faulted = TRUE;
    return Status;
  }

  D->Running = D->Faulted = FALSE;
  return EFI_SUCCESS;
}

EFI_STATUS
EqosDmaFree (
  EQOS_DMA  *D
  )
{
  if (!D || D->Running || D->Faulted) {
    return EFI_NOT_READY;
  }

  if (!D->Allocation) {
    return EFI_SUCCESS;
  }

  EFI_STATUS  Status;

  if (D->Mapping) {
    Status = DmaUnmap (D->Mapping);
    if (EFI_ERROR (Status)) {
      return Status;
    }

    D->Mapping = NULL;
  }

  Status = DmaFreeBuffer (D->Pages, D->Allocation);
  if (!EFI_ERROR (Status)) {
    ZeroMem (D, sizeof (*D));
  }

  return Status;
}

EFI_STATUS
EqosTransmit (
  EQOS_DMA  *D,
  VOID         *Buffer,
  UINTN        Bytes
  )
{
  if (!D || !Buffer || (Bytes < 14) || (Bytes > EQOS_FRAME_BYTES)) {
    return EFI_INVALID_PARAMETER;
  }

  if (!D->Running || D->Faulted) {
    return EFI_NOT_READY;
  }

  UINTN  Index = D->TxNext;

  if ((D->TxCount == EQOS_TX) || (D->Tx[Index].Word[3] & OWN)) {
    return EFI_NOT_READY;
  }

  UINT8  *Copy = D->TxBytes + Index * EQOS_FRAME_BYTES;

  CopyMem (Copy, Buffer, Bytes);
  EFI_PHYSICAL_ADDRESS  Bus = Address (D, Copy);

  D->Tx[Index].Word[0] = (UINT32)Bus;
  D->Tx[Index].Word[1] = (UINT32)(Bus >> 32);
  D->Tx[Index].Word[2] = (UINT32)Bytes;
  D->Original[Index]   = Buffer;
  MemoryFence ();
  D->Tx[Index].Word[3] = OWN | FIRST | LAST | (UINT32)Bytes;
  D->TxCount++;
  D->TxNext = (Index + 1) % EQOS_TX;
  MemoryFence ();
  MmioWrite32 (D->Port->Base + DMA_TX_TAIL, (UINT32)Address (D, &D->Tx[D->TxNext]));
  return EFI_SUCCESS;
}

EFI_STATUS
EqosReclaim (
  EQOS_DMA  *D,
  VOID         **Buffer
  )
{
  if (!D || !Buffer) {
    return EFI_INVALID_PARAMETER;
  }

  *Buffer = NULL;
  if (!D->Running || D->Faulted) {
    return EFI_NOT_READY;
  }

  if (!D->TxCount || (D->Tx[D->TxHead].Word[3] & OWN)) {
    return EFI_SUCCESS;
  }

  MemoryFence ();
  UINT32  Status = D->Tx[D->TxHead].Word[3];

  *Buffer                = D->Original[D->TxHead];
  D->Original[D->TxHead] = NULL;
  D->TxCount--;
  D->TxHead = (D->TxHead + 1) % EQOS_TX;
  if (Status & ERROR) {
    D->TxError++;
    return EFI_DEVICE_ERROR;
  }

  D->TxGood++;
  return EFI_SUCCESS;
}

BOOLEAN
EqosPacketReady (
  EQOS_DMA  *D
  )
{
  return D && D->Running && !D->Faulted && !(D->Rx[D->RxHead].Word[3] & OWN);
}

EFI_STATUS
EqosReceive (
  EQOS_DMA  *D,
  VOID         *Buffer,
  UINTN        *Bytes
  )
{
  if (!D || !Bytes) {
    return EFI_INVALID_PARAMETER;
  }

  if (!EqosPacketReady (D)) {
    return EFI_NOT_READY;
  }

  MemoryFence ();
  UINT32  Status = D->Rx[D->RxHead].Word[3];
  UINTN   Length = Status & RX_DESCRIPTOR_LENGTH_MASK;

  if (((Status & (FIRST | LAST | ERROR | RX_DESCRIPTOR_CONTEXT)) != (FIRST | LAST)) || (Length < 14) ||
      (Length > EQOS_FRAME_BYTES))
  {
    D->RxError++;
    RxReturn (D, D->RxHead);
    D->RxHead = (D->RxHead + 1) % EQOS_RX;
    return EFI_DEVICE_ERROR;
  }

  UINTN  Capacity = *Bytes;

  *Bytes = Length;

  if (Capacity < Length) {
    return EFI_BUFFER_TOO_SMALL;
  }

  if (!Buffer) {
    return EFI_INVALID_PARAMETER;
  }

  CopyMem (Buffer, D->RxBytes + D->RxHead * EQOS_FRAME_BYTES, Length);
  D->RxGood++;
  RxReturn (D, D->RxHead);
  D->RxHead = (D->RxHead + 1) % EQOS_RX;
  return EFI_SUCCESS;
}
