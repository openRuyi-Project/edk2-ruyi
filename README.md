# edk2-ruyi

EDK2 platform support for [ruyifirmware](https://github.com/openRuyi-Project/ruyifirmware).
Use ruyifirmware to build firmware images for these boards.

| Platform package | Board | Documentation |
| --- | --- | --- |
| `SpacemitPlatformPkg` | SpacemiT K3 Pico ITX and K3 CoM260 IFX | [K3](SpacemitPlatformPkg/README.md) |
| `SiFivePlatformPkg` | SiFive HiFive Unmatched A00 | [Unmatched](SiFivePlatformPkg/README.md) |
| `EswinPlatformPkg` | SiFive HiFive Premier P550, Milk-V Megrez and PINE64 STARPro64 | [P550](https://github.com/openRuyi-Project/ruyifirmware/blob/ruyi/docs/p550/README.md), [Megrez](https://github.com/openRuyi-Project/ruyifirmware/blob/ruyi/docs/megrez/README.md), [StarPro64](https://github.com/openRuyi-Project/ruyifirmware/blob/ruyi/docs/starpro64/README.md) |
| `EswinPlatformPkg` | ESWIN D560 | [D560](https://github.com/openRuyi-Project/ruyifirmware/blob/ruyi/docs/d560/README.md) |
| `SophgoPlatformPkg` | Milk-V Pioneer, SOPHGO EVB v1 and v2, SOPHGO Pisces SRA1-20 | [SG2042](https://github.com/openRuyi-Project/ruyifirmware/blob/ruyi/docs/sg2042/README.md) |
| `SophgoPlatformPkg` | SOPHGO SG2044 SRD3-10 and SRD3-12 | [SG2044](https://github.com/openRuyi-Project/ruyifirmware/blob/ruyi/docs/sg2044/README.md) |

The shared DSC sets the firmware vendor and version for UEFI Setup and
SMBIOS. Pass `-D "FIRMWARE_VER=Ruyi test"` to `build` to override the
version. Use printable ASCII for SMBIOS strings.

On boards with System Information, UEFI Setup displays the active CPU
profile and clocks, installed memory, PCIe devices and link speeds,
and whole-disk information.
Each page can refresh information from devices already enumerated by UEFI.
Unavailable details are shown as unknown.

On boards with UEFI driver emulation, open Platform Settings to control
non-native UEFI drivers. Ruyi Firmware enables emulation by default on
these boards. On SG2044, the same menu offers Large BAR and RVA23U64
emulation. Save changes and restart to apply them.

The shared settings protocol stores defaults through a platform backend.
UEFI variables can optionally override them. See [Platform settings](RuyiPlatformPkg/PlatformSettings.md).
Firmware Update preserves the following settings.

| Update through Firmware Update | K3 | Unmatched | P550 | Megrez and StarPro64 | D560 | SG2042 Pioneer and EVBs | SG2044 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Nonvolatile UEFI variables | Preserved | Preserved | Preserved | Preserved | Preserved on SPI0 | Preserved on SPI1 | Preserved on SPI0 |
| Platform defaults | Preserved | Preserved | Preserved | Preserved | Preserved on SPI0 | Preserved on SPI1 | Preserved on SPI0 |
| CPU mode | Preserved | Not applicable | Preserved | Not applicable | Not applicable | Not applicable | Not applicable |
| DDR ECC setting | Not applicable | Not applicable | Preserved | Preserved | Not applicable | Not applicable | Not applicable |

On D560, Firmware Update installs both die images from one file and
preserves D2D calibration on both dies. Die 0 holds the UEFI variables.

On Pioneer, SG2042 EVBs and SG2044, Firmware Update preserves the
`ruyi-vars` partition. On SG2044 it also preserves the Large BAR and
instruction compatibility settings. RAM-backed settings last until reset.

Raw programming bypasses the updater's preservation policy. The Unmatched
8 MiB image excludes UEFI variable storage. A full-chip erase removes it.

### SOPHGO Pisces

Use OpenBMC to install the same image on SPI1 and SPI3. Installation
resets UEFI variables and selects the default **Compact** layout.

Open **Platform Settings** and select **Dual-socket memory layout**.
Keep **Compact** (64 GiB per socket) with openRuyi Linux `ruyi/v7.3.9-3`.
**High memory** maps socket 1 at 512 GiB. It requires RV64 HIGHMEM and
EFI support for memory above the Sv39 direct map. Save the setting and
power-cycle both sockets together. The firmware updates the memory
nodes in the same board DTB.

## Graphics drivers

On boards with UEFI driver emulation, onboard option ROMs use x64 by
default. AMD GCN display devices in the platform PCI ID list instead
use AMD ARM64 GOP 1.68 for early GCN,
Polaris and Vega M. Other devices, including Vega 10/12/20 and RDNA,
retain onboard x64 GOPs. The GCN replacement path is experimental.
Image and binding policies select one driver family per controller while
preserving the original ROM data. Failed replacements do not fall back
to the onboard x64 GOP. Builds with `X64EMU_ENABLE=FALSE` omit the emulator
and hide its Setup option on all boards.

The build fetches unmodified `Arm64Gop_1_68.efi` from AMD's RN-AAR
release and checks its fixed SHA-256 hash. Set `AMD_GOP_DIR` to a
directory containing this file to build without downloading it.

See the platform documentation for CPU modes, build options and installation.
