# Common UEFI features

Provide the same basic UEFI features, user-visible behavior and defaults on
every supported board. Define shared policy and DXE components once in
`RuyiPlatformPkg`. Keep controller drivers and board wiring in the
platform packages.

Package the same `RuyiFirmware.bmp` on every board. Display the Ruyi logo
during boot and on the Setup front page whenever GOP output is available.

Treat a difference in a basic feature as a defect unless a hardware or
firmware protocol dependency explains it. When reviewing a shared FDF,
list each conditional, what each branch includes or omits, and the
dependency that justifies the difference. Check the generated firmware
volumes to establish which differences reach the images.

# Device tree handoff

On platforms that hand a DTB to the operating system, apply firmware
fixups directly to that DTB at runtime. Do not add DTSI files to override
the board device tree when compiling it. Pass the updated DTB through
later fixups and on to the OS. ACPI-based OS handoff is outside the
scope of this rule.

# SG2042 OpenSBI load address

On single-socket and dual-socket SG2042 systems, load OpenSBI only at
physical address `0x0`. This applies to all builds, including test images.

# RISC-V UEFI address mapping

When Boot Services enable paging, identity-map every range published by
`GetMemoryMap()` (VA = PA). Check that both ends of each range are valid
virtual addresses in the selected paging mode. Keep any private CPU aliases
for other MMIO inside the driver. Use real physical addresses in EFI memory
descriptors and hardware resource descriptions.

Runtime services must also work in physical addressing mode before
`SetVirtualAddressMap()`. After a successful switch, use the virtual
addresses assigned by the OS for runtime pointers. Preserve physical
addresses wherever an interface requires them.

See the [UEFI RISC-V platform binding](https://uefi.org/specs/UEFI/2.11/02_Overview.html#risc-v-platforms)
and [UEFI runtime services](https://uefi.org/specs/UEFI/2.11/08_Services_Runtime_Services.html#setvirtualaddressmap).

# Firmware console layout

Keep the serial console and UEFI Setup at 80 columns by 25 rows on every
board. Render the 80×25 graphics console across the entire active GOP
resolution. Use the same cell boundaries for text, background, cursor,
scrolling and the Setup banner. Keep the boot logo's aspect ratio.

# Fastboot SPI targets

Name physical boot NOR targets `spi0`, `spi1` and so on, including on
boards with one chip. Assign numbers by board wiring and report the
capacity of each chip. Fetch reads the named chip. Flash replaces the
contents of that chip, including its UEFI variable store and platform
settings. Erase the remaining bytes when the raw image is shorter than
the chip. Keep the historical `spi` alias for existing single-chip boards.

Use `firmware` for a board firmware update. Apply the same image checks,
readback and variable preservation rules as Setup Firmware Update. On
the D560, `spi0` is die 0 and `spi1` is die 1. The `firmware` target
takes one paired file and preserves calibration on both dies. Only die 0
contains the UEFI variables.

# UEFI settings menus

Use `Firmware Setup` for the F12 boot menu entry that opens UEFI Setup.
Include `RuyiPlatformPkg/Setup.fdf.inc` in the platform FDF. Apply
`RuleOverride = SETUP` to the single `UiApp.inf` entry in the DXE firmware
volume. On a fresh installation, the boot manager uses that UI string
when it creates the Setup boot option.

Verify the UiApp file GUID and UI string in the built firmware volume.
Start with an empty UEFI variable store and select `Firmware Setup` in
the F12 menu to verify that it opens Setup.

Show all supported platform options in one flat list on the
`Platform Settings` page. Keep the distinction between shared and
SoC-specific options in the source code.

Keep the form and reusable settings in `RuyiPlatformPkg`. Keep SoC-specific
options and their hardware and storage dependencies in the SoC package.
