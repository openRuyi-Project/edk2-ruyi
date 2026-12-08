/** SPDX-License-Identifier: BSD-2-Clause-Patent */
#include <Uefi.h>
#include <Library/EqosLib.h>
#include <Library/FdtHardwareLib.h>
#include <Library/FdtLib.h>
#include <Library/IoLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/TimerLib.h>

#define TOP_MISC_CONTROL   0x08
#define RGMII0_DISABLE_RX_DELAY  BIT16
#define FPLL0_CTRL        0xf4
#define HSPERI_DIV        0x11c
#define TX_DIV            0xfc
#define USE_DIV_REGISTER  BIT3
#define DIV_RUN           BIT0
#define DIV_GATE          BIT4
#define CLOCK_ENABLE      0x04
#define GMAC_CLOCKS       (BIT27 | BIT28)
#define GPIO_CLOCK        BIT19
#define GMAC_RESET        BIT30
#define GPIO_DIRECTION    4

typedef struct {
  EQOS_PORT Port;
  UINTN Clock, Reset, Gpio;
  UINT32 GpioMask, GpioIdle, PllHz, Speed;
  UINT32 SavedGates, SavedDiv, SavedReset, SavedDir, SavedData;
} SG2044_EQOS_PORT;

STATIC EFI_STATUS
Map (CONST VOID *Fdt, INT32 Node, UINTN Minimum, UINTN *Base)
{
  UINTN Size;
  EFI_STATUS Status = FdtGetMmio (Fdt, Node, 0, Minimum, Base, &Size);
  return EFI_ERROR (Status) ? Status : FdtMapMmio (*Base, Size);
}

STATIC CONST UINT32 *
Cells (CONST VOID *Fdt, INT32 Node, CONST CHAR8 *Name, UINTN Count)
{
  INT32 Bytes;
  CONST UINT32 *Value = FdtGetProp (Fdt, Node, Name, &Bytes);
  return Value != NULL && Bytes == (INT32)(Count * sizeof (*Value)) ? Value : NULL;
}

STATIC UINT32
TxDivider (UINT32 PllHz, UINT32 Speed)
{
  UINT32 Hz;
  switch (Speed) {
    case 10:   Hz = 2500000;   break;
    case 100:  Hz = 25000000;  break;
    case 1000: Hz = 125000000; break;
    default: return 0;
  }
  UINT32 Div = PllHz / Hz;
  return (PllHz % Hz == 0 && Div <= MAX_UINT8) ? Div : 0;
}

INT32
EqosNextNode (CONST VOID *Fdt, INT32 Previous)
{
  return FdtNodeOffsetByCompatible (Fdt, Previous, "sophgo,sg2044-dwmac");
}

EFI_STATUS
EqosParse (CONST VOID *Fdt, INT32 Node, EQOS_PORT **Result)
{
  *Result = NULL;
  if (FdtStringListSearch (Fdt, Node, "phy-mode", "rgmii-id") < 0) { return EFI_UNSUPPORTED; }
  CONST UINT32 *Value = Cells (Fdt, Node, "phy-handle", 1);
  if (Value == NULL) { return EFI_NOT_FOUND; }
  INT32 Phy = FdtNodeOffsetByPhandle (Fdt, Fdt32ToCpu (*Value));
  CONST UINT32 *Addr = Cells (Fdt, Phy, "reg", 1);
  CONST UINT32 *Gpio = Cells (Fdt, Phy, "reset-gpios", 3);
  CONST UINT32 *Assert = Cells (Fdt, Phy, "reset-assert-us", 1);
  CONST UINT32 *Release = Cells (Fdt, Phy, "reset-deassert-us", 1);
  if (!Addr || Fdt32ToCpu (*Addr) > 31 || !Gpio || Fdt32ToCpu (Gpio[1]) > 31 ||
      Fdt32ToCpu (Gpio[2]) > 1 || !Assert || !Release) { return EFI_COMPROMISED_DATA; }
  INT32 PortA = FdtNodeOffsetByPhandle (Fdt, Fdt32ToCpu (Gpio[0]));
  INT32 Clock = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2044-clk");
  CONST UINT32 *Reset = Cells (Fdt, Node, "resets", 2);
  if (PortA < 0 || Clock < 0 || !Reset || Fdt32ToCpu (Reset[1]) != 30) { return EFI_UNSUPPORTED; }
  INT32 Syscon = FdtNodeOffsetByCompatible (Fdt, -1, "sophgo,sg2044-top-syscon");
  Value = Cells (Fdt, Syscon, "clocks", 1);
  if (!Value) { return EFI_COMPROMISED_DATA; }
  INT32 Osc = FdtNodeOffsetByPhandle (Fdt, Fdt32ToCpu (*Value));
  Value = Cells (Fdt, Osc, "clock-frequency", 1);
  if (!Value) { return EFI_COMPROMISED_DATA; }
  SG2044_EQOS_PORT *Hw = AllocateZeroPool (sizeof (*Hw));
  if (!Hw) { return EFI_OUT_OF_RESOURCES; }
  EQOS_PORT *P = &Hw->Port;
  UINTN Top;
  EFI_STATUS Status = Map (Fdt, Node, 0x1200, &P->Base);
  if (!EFI_ERROR (Status)) { Status = Map (Fdt, Clock, HSPERI_DIV + 4, &Hw->Clock); }
  if (!EFI_ERROR (Status)) { Status = Map (Fdt, Syscon, FPLL0_CTRL + 4, &Top); }
  if (!EFI_ERROR (Status)) { Status = Map (Fdt, FdtNodeOffsetByPhandle (Fdt, Fdt32ToCpu (*Reset)), 4, &Hw->Reset); }
  if (!EFI_ERROR (Status)) { Status = Map (Fdt, FdtParentOffset (Fdt, PortA), 8, &Hw->Gpio); }
  if (EFI_ERROR (Status)) { FreePool (Hw); return Status; }
  UINT32 Pll = MmioRead32 (Top + FPLL0_CTRL);
  UINT32 Denominator = ((Pll >> 12) & 63) * (1 + ((Pll >> 18) & 7)) * (1 + ((Pll >> 21) & 7));
  if (Denominator == 0) { FreePool (Hw); return EFI_DEVICE_ERROR; }
  Hw->PllHz = (UINT32)(((UINT64)Fdt32ToCpu (*Value) * (Pll & 0xfff)) / Denominator);
  if (TxDivider (Hw->PllHz, 10))   { P->LinkSpeeds |= EQOS_SPEED_10; }
  if (TxDivider (Hw->PllHz, 100))  { P->LinkSpeeds |= EQOS_SPEED_100; }
  if (TxDivider (Hw->PllHz, 1000)) { P->LinkSpeeds |= EQOS_SPEED_1000; }
  if (!P->LinkSpeeds) { FreePool (Hw); return EFI_UNSUPPORTED; }
  UINT32 Div = MmioRead32 (Hw->Clock + HSPERI_DIV);
  P->CsrRate = Hw->PllHz / ((Div & USE_DIV_REGISTER) ? MAX (1U, (Div >> 16) & 255) : 8);
  if (P->CsrRate < 20000000 || P->CsrRate > 300000000) { FreePool (Hw); return EFI_UNSUPPORTED; }
  P->MdioRange = P->CsrRate < 35000000 ? 2 : P->CsrRate < 60000000 ? 3 :
                 P->CsrRate < 100000000 ? 0 : P->CsrRate < 150000000 ? 1 : P->CsrRate < 250000000 ? 4 : 5;
  Hw->GpioMask = BIT0 << Fdt32ToCpu (Gpio[1]);
  Hw->GpioIdle = Fdt32ToCpu (Gpio[2]) ? Hw->GpioMask : 0;
  P->Fdt = Fdt;
  P->Node = Node;
  P->PhyNode = Phy;
  P->PhyAddress = Fdt32ToCpu (*Addr);
  P->AssertUs = Fdt32ToCpu (*Assert);
  P->DeassertUs = Fdt32ToCpu (*Release);
  P->DelayFlags = BIT0 | BIT1;
  // SRD3-10 AXI uses aligned bursts of 4, 8 and 16 beats.
  P->DmaBusMode = BIT11 | BIT12 | BIT1 | BIT2 | BIT3 | (2U << 16) | (1U << 24);
  // The PHY supplies the rgmii-id delays. Keep the MAC RX bypass set for the OS
  // even if SNP initialization stops before the network device is started.
  MmioOr32 (Top + TOP_MISC_CONTROL, RGMII0_DISABLE_RX_DELAY);
  *Result = P;
  return EFI_SUCCESS;
}

EFI_STATUS
EqosSetLink (EQOS_PORT *P, UINT32 Speed, BOOLEAN FullDuplex)
{
  SG2044_EQOS_PORT *Hw = (SG2044_EQOS_PORT *)P;
  if (!P || !P->Owned) { return EFI_NOT_READY; }
  if (Speed == Hw->Speed) { return EFI_SUCCESS; }
  UINT32 Div = TxDivider (Hw->PllHz, Speed);
  if (Div == 0) { return EFI_UNSUPPORTED; }
  UINTN Reg = Hw->Clock + TX_DIV;
  UINT32 Current = MmioRead32 (Reg);
  UINT32 OldDiv = (Current & USE_DIV_REGISTER) ? ((Current >> 16) & 255) : 16;
  if (Div != OldDiv) {
    MmioAnd32 (Reg, ~DIV_RUN);
    MmioAndThenOr32 (Reg, ~(255U << 16), (Div << 16) | USE_DIV_REGISTER);
    MmioOr32 (Reg, DIV_RUN | DIV_GATE);
  }
  Hw->Speed = Speed;
  return EFI_SUCCESS;
}

EFI_STATUS
EqosPrepare (EQOS_PORT *P)
{
  SG2044_EQOS_PORT *Hw = (SG2044_EQOS_PORT *)P;
  if (!P || P->Owned) { return EFI_INVALID_PARAMETER; }
  Hw->SavedGates = MmioRead32 (Hw->Clock + CLOCK_ENABLE);
  Hw->SavedDiv = MmioRead32 (Hw->Clock + TX_DIV);
  Hw->SavedReset = MmioRead32 (Hw->Reset);
  MmioOr32 (Hw->Clock + CLOCK_ENABLE, GPIO_CLOCK | GMAC_CLOCKS);
  Hw->SavedData = MmioRead32 (Hw->Gpio);
  Hw->SavedDir = MmioRead32 (Hw->Gpio + GPIO_DIRECTION);
  P->Owned = TRUE;
  UINT32 Speed = (P->LinkSpeeds & EQOS_SPEED_1000) ? 1000 :
                 (P->LinkSpeeds & EQOS_SPEED_100) ? 100 : 10;
  EFI_STATUS Status = EqosSetLink (P, Speed, TRUE);
  if (EFI_ERROR (Status)) { return Status; }
  MmioOr32 (Hw->Reset, GMAC_RESET);
  if ((MmioRead32 (P->Base + 0x110) & 255) != 0x53) { return EFI_UNSUPPORTED; }
  UINT32 Width = (MmioRead32 (P->Base + 0x120) >> 14) & 3;
  if (Width > 2) { return EFI_UNSUPPORTED; }
  P->AddressBits = 32 + Width * 8;
  MmioAndThenOr32 (Hw->Gpio, ~Hw->GpioMask, Hw->GpioIdle ^ Hw->GpioMask);
  MmioOr32 (Hw->Gpio + GPIO_DIRECTION, Hw->GpioMask);
  MicroSecondDelay (P->AssertUs);
  MmioAndThenOr32 (Hw->Gpio, ~Hw->GpioMask, Hw->GpioIdle);
  MicroSecondDelay (P->DeassertUs);
  P->Ready = TRUE;
  for (UINTN I = 0; I < 100; I++) {
    UINT16 Id;
    Status = EqosMdioRead (P, 2, &Id);
    if (EFI_ERROR (Status)) { return Status; }
    if (Id != MAX_UINT16 && Id != 0) { return EFI_SUCCESS; }
    MicroSecondDelay (1000);
  }
  return EFI_TIMEOUT;
}

EFI_STATUS
EqosPark (EQOS_PORT *P)
{
  SG2044_EQOS_PORT *Hw = (SG2044_EQOS_PORT *)P;
  if (!P || !P->Owned) { return EFI_NOT_READY; }
  MmioAndThenOr32 (Hw->Gpio, ~Hw->GpioMask, Hw->SavedData & Hw->GpioMask);
  MmioAndThenOr32 (Hw->Gpio + GPIO_DIRECTION, ~Hw->GpioMask, Hw->SavedDir & Hw->GpioMask);
  MmioAnd32 (Hw->Clock + TX_DIV, ~DIV_RUN);
  MmioWrite32 (Hw->Clock + TX_DIV, Hw->SavedDiv);
  MmioAndThenOr32 (Hw->Reset, ~GMAC_RESET, Hw->SavedReset & GMAC_RESET);
  MmioAnd32 (Hw->Clock + CLOCK_ENABLE, ~((GPIO_CLOCK | GMAC_CLOCKS) & ~Hw->SavedGates));
  P->Ready = P->Owned = P->PhyConfigured = FALSE;
  Hw->Speed = 0;
  return EFI_SUCCESS;
}
