# External research: PCIe ECAM enumeration and GICv2m MSI-X (C2O, g-utm-pci)
**Date:** 2026-12-09

Scope: public sources only (no PCI-SIG text). Clean-room: no Linux, BSD, QEMU or EDK2 source was opened. See the gotchas section for search-snippet exposure.

## Sources (opened, with date)
- [S1] dt-schema `pci/host-generic-pci.yaml` (Linux-tree copy of the DT binding YAML, read as spec text): https://www.kernel.org/doc/Documentation/devicetree/bindings/pci/host-generic-pci.yaml . Undated page. Opened.
- [S2] Arm Base System Architecture 1.0C, DEN0094C (copyright 2020-2022): https://documentation-service.arm.com/static/635fa581c7882d1f2d3415da . Opened, pages 23, 24, 35-36, 53-57.
- [S3] Arm SBSA 6.1, DEN0029E (2020): https://documentation-service.arm.com/static/5fae501cca04df4095c1c98c . Opened, but only a 25-page excerpt (TOC, Level 3 and App. A). No GICv2m content.
- [S4] Arm SBSA v3.1, ARM-DEN-0029A (issue A, 27 Feb 2017), unofficial mirror: https://kib.kiev.ua/x86docs/ARM/BSA/Server_Base_System_Architecture_v3_1_ARM_DEN_0029A.pdf . Opened, pages 2-5 and 42-43 (App. D, sections 8.4-8.5). The annex with register offsets is not in this copy.
- [S5] IEEE 1275-1994 "PCI Bus Binding to Open Firmware", Revision 2.1 (revision history ends 29 Aug 1998): https://www.devicetree.org/open-firmware/bindings/pci/pci2_1.pdf . Opened, pages 1-3, 6-11, 15-19.
- [S6] Devicetree Specification v0.3 (devicetree.org, (c) 2016-2017), "The Devicetree": https://devicetree-specification.readthedocs.io/en/v0.3/devicetree-basics.html . Opened. Gives ranges (sec 2.3.8) and interrupt-map (sec 2.4.3.1) with an example. No PCI bit layout.
- [S7] Linux-tree text binding `pci/pci.txt` (superseded by dtschema per a 2025 patch, seen in a search snippet): https://www.kernel.org/doc/Documentation/devicetree/bindings/pci/pci.txt . Opened; gives the BDF form of phys.hi and the ARI note.
- [S8] AMD/Xilinx PG213 "PCIe4 UltraScale+ Configuration Space" (web doc, undated in fetch): https://docs.amd.com/r/en-US/pg213-pcie4-ultrascale-plus/Configuration-Space . Opened, Table 1 (Type 0 and Type 1 header offsets).
- [S9] AMD/Xilinx PG195 "PCIe DMA", MSI-X vector table and PBA (web doc, undated in fetch): https://docs.amd.com/r/en-US/pg195-pcie-dma/MSI-X-Vector-Table-and-PBA-0x8 . Opened.
- [S10] Microsoft Learn, `_PCI_COMMON_CONFIG (wdm.h)`, updated 2024-02-22: https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/wdm/ns-wdm-_pci_common_config . Opened. Field names and read-only list only; no offsets or bit numbers.
- [S11] Wikipedia "PCI configuration space" (secondary; undated): https://en.wikipedia.org/wiki/PCI_configuration_space . Opened. Secondary only.
- [S12] John H. Baldwin, "PCI Interrupts for x86 Machines under FreeBSD", BSDCan 2007 paper (a paper, not code; secondary): https://people.freebsd.org/~jhb/papers/bsdcan/2007/article/node5.html . Opened.
- [S13] Intel 13th Gen Core Datasheet Vol 2, PCIE_CAPID offset 70 (dated 07/13/2023): https://edc.intel.com/content/www/us/en/design/publications/13th-generation-core-processors-datasheet-volume-2-of-2/pcie-capability-id-pcie-capid-offset-70 . Opened, but the value table was not in the part I could read.

Not readable from my fetcher: OSDev wiki (wiki.osdev.org, osdev.org and osdev.wiki all returned 403), developer.arm.com (redirects; GIC spec pages not reached), Intel edc register pages (too long, no bit tables reached), Scribd BSA copy (not opened), openfirmware.info (not found).

## Key findings (per fact, with sources)

### 1. ECAM address formula
- Config address = ECAM base + (bus << 20 | device << 15 | function << 12) + register offset. (S2 Table 22, p.53; S1 ECAM paragraph)
- Bit slices: bus 27:20 (8 bits, 1 to 8 bus bits allowed); device 19:15; function 14:12; extended register 11:8; register 7:2; byte 1:0. (S2 p.53)
- 4 KiB per function: "ECAM adds 4 bits for 4 KB of function space." (S1)
- 256 buses = 2^8 x 2^20 = 256 MiB. (derived from the S2 bus field width)
- reg base is the config base for the first bus in bus-range, or bus 0 if bus-range is absent. (S1 reg entry)
- After firmware hands over, ECAM accesses must work with no OS programming. (S2 RPCI_IN_02, p.53)
- Non-existent functions on the root bus must read all 1s, with no error reported. (S2 RPCI_IN_07, p.54)

### 2. Type 0 header offsets
- 00h Vendor/Device ID; 04h Status/Command; 08h Class/Rev ID; 0Ch BIST/Header type/Latency/Cache line; 10h-24h BAR0-BAR5; 2Ch subsystem IDs; 30h expansion ROM BAR; 34h Capabilities pointer; 3Ch Max_Lat/Min_Gnt/IntrPin/IntrLine. (S8 Table 1; the 3Ch row is shared, so the byte split is not shown)
- Field names: Command, Status, HeaderType, InterruptLine, InterruptPin; VendorID, DeviceID, HeaderType and InterruptPin are read-only to drivers. (S10)
- Absent device: reads return all 1s, so a 16-bit vendor ID reads 0xFFFF. (S11 says all ones for a missing function 0; S2 RPCI_IN_07 for ECAM. The 0xFFFF value itself is derived.)
- Interrupt pin: 1=INTA, 2=INTB, 3=INTC, 4=INTD, from the Configuration Interrupt Pin register. (S5 section 4.1.1, "interrupts")
- Multi-function bit (bit 7 of header type), command bit numbers and status capability-list bit: see Unverified.

### 3. BAR decoding and sizing
- BAR offsets for a function: rrrrrrrr = 0x10, 0x14, 0x18, 0x1c, 0x20, 0x24; 64-bit BARs take a register pair. (S5 phys.hi table, p.5)
- Bit 0: 0 = memory, 1 = I/O. Bits 2:1 type: 00 any 32-bit, 01 below 1 MB, 10 any 64-bit. Bit 3 prefetchable. Memory base bits 31:4; I/O base bits 31:2. (S11, secondary)
- phys.hi space codes ss: 00 config, 01 I/O, 10 32-bit memory, 11 64-bit memory. p = prefetchable (reflects the BAR's P bit); t = aliased, or below 1 MB (memory) / 64 KB (I/O). (S5 p.4-5)
- phys.hi bit layout: n p t 0 0 ss(2) bus(8) dev(5) func(3) reg(8), 32 bits. (S5 p.4)
- Sizing: disable I/O and memory decode in Command first; write all 1s to the BAR, read back; size = inverted masked value + 1, a power of two; base aligned to size. (S5 p.2 and p.10; S11 for the write/read-back method)
- I/O BARs may be 16-bit (upper 16 bits read 0). (S5 p.2)
- Behind a bridge, non-prefetchable memory is 32-bit only, so endpoints there need 32-bit NP BARs. (S2 p.56, I-notes and RPCI_MM_04 on p.56-57)

### 4. Type 1 (bridge) header
- Root port must look like a Type 1 PCI-PCI bridge with all Type 1 registers and the PCIe capability. (S2 RPCI_IN_05, p.53)
- Bus numbers: bus-range = [bus of the controller, largest subordinate bus]. (S5 p.11). Root port sends configs to its subordinate range, between secondary (exclusive) and subordinate (inclusive). (S2 RPCI_IN_10, p.54)
- Type 1 register offsets (primary, secondary, subordinate bytes): not confirmed. See Unverified.
- Whether QEMU virt needs bridge handling for bus-0 devices: not verified here.

### 5. Capability list
- Capabilities pointer at 34h. (S8)
- Each entry: ID byte then next-pointer byte. (S11, secondary)
- Capability IDs for MSI, PCIe and MSI-X: not confirmed from a public document I could read (values withheld). See Unverified.

### 6. MSI-X
- Table entry is 16 bytes: +00 Address low, +04 Address high, +08 Data, +0C Vector Control. (S9; table at base 0x8000 with vector 31 at 0x1F0)
- Vector Control bit 0 = Mask; when 1, the vector does not generate a message. Bits 31:1 reserved. Default control 0xFFFFFFFF (vectors start masked). (S9)
- MSI-X Enable must be set in the MSI-X control word before the table is written. (S9)
- PBA: one bit per vector, bit 0 = vector 0; in the S9 example it sits at table base + 0xFE0. (S9, example layout only)
- MSI and MSI-X are edge-triggered and delivered as a memory write. (S2 E.4, p.56; S4 8.4, p.42)
- Required for PCIe devices; each MSI-X should trigger a unique interrupt ID and need no device-specific software to service it. (S2 RPCI_MSI_1 and _2, p.56-57; S4 8.4, p.42)

### 7. Legacy INTx and interrupt-map
- Pin values 1-4 = INTA-INTD. (S5 section 4.1.1). The "0 = no interrupt" value is not stated in S5 and is unverified.
- Swizzle across a PCI-PCI bridge: upstream pin = (slot + pin) mod 4, with INTA=0 ... INTD=3 (zero-based). Worked example: slot 1 INTA maps to bridge INTB. Table 24-13 of "PCI System Architecture" is cited. (S12, secondary, 2007)
- interrupt-map property exists (sec 2.4.3.1 of S6); the child unit address plus pin is the key. The PCI-specific key encoding is in the Open Firmware "Interrupt Mapping" recommended practice (not reached). See Unverified.
- Legacy INTA-D must become SPIs: one unique SPI per legacy line per PHB; SPI IDs are implementation-defined; each programmed level-sensitive in GICD_ICFGR. (S2 E.6, p.57; S4 8.5, p.43)
- The PCIe root complex needs a level interrupt for legacy support. (S2 section 3.5.2 note, p.24)

### 8. GICv2m (MSI frame)
- Systems with GICv2 plus v2m: MSI[X] to SPI. GICv2 alone: no PCIe support. (S2 Table 2, p.23)
- GICv2m has an MSI_SETSPI_NS register; a VM can see separate copies on separate pages; each copy targets a unique SPI set. (S4 8.4.1, p.42)
- Architectural maximum SPI quoted as 988, in the GICv3 context. (S4 8.4.2, p.42)
- Frame registers MSI_TYPER (SPI base and count), MSI_SETSPI_NS, MSI_IIDR: offsets not confirmed from a public document I could read (values withheld). See Unverified.
- Device MSI write: address = frame base + 0x40, data = SPI number. Not confirmed. See Unverified.

## Current best practices
- Take the ECAM base and bus-range from the DT reg/bus-range (or MCFG), then compute addresses with the S2 bit slices. Do not hard-code a base.
- Treat all-1s config reads as absent (S2 RPCI_IN_07; S11).
- Mask all MSI-X vectors before writing table entries; set MSI-X Enable first (S9).
- Map each legacy INTx line to a unique level-sensitive SPI (S2 E.6; S4 8.5). Use MSI/MSI-X where the device supports it.

## Breaking changes / gotchas
- Pin encoding differs: IEEE 1275 uses 1-4 (S5); the bridge swizzle formula uses 0-3 (S12). Convert once, at one place.
- The dt-schema host-generic-pci.yaml does not require msi-map or dma-coherent for pci-host-ecam-generic; dma-coherent is required only for arm,juno-r1-pcie. (S1). msi-map is defined elsewhere (not read).
- ranges must include a non-prefetchable memory window; prefetchable and I/O windows are optional. (S1)
- The SBSA 6.1 (DEN0029E) copy I could read has no GICv2m annex; the GICv2m register map must come from an annex I did not reach.
- Clean-room exposure (important): several search results returned text from Linux (pci_regs.h, irq-gic-v2m.c, drivers/pci/irq.c), QEMU (arm_gicv2m.c), Fuchsia/Zircon and crosvm source as snippets. I did not open those pages, but the snippet content reached my context. The values that came only from those snippets are listed as UNVERIFIED below. Before C2O uses them, re-derive them from a spec the team can read cleanly, or have a second person check them.
- Intel and OSDev pages were too long or returned 403; no bit tables were confirmed from them.

## Unverified (could not confirm from a public document I could read)
- Command register bit numbers (memory space, bus master, INTx disable), status bit for the capabilities list, header-type multi-function bit. (values withheld: seen only in source-code snippets; to be confirmed by observation, see RESEARCH.md decision 1)
- Interrupt Line and Pin byte offsets 3Ch and 3Dh (S8 groups them in one row).
- Capability ID values for MSI, PCIe and MSI-X (values withheld: seen only in source-code snippets; to be confirmed by observation, see RESEARCH.md decision 1). The vendor-specific ID is stated by the virtio spec (cap_vndr).
- MSI capability layout; MSI-X Message Control fields (table size, function mask, enable) and Table/PBA BIR and offset fields (values withheld: seen only in source-code snippets; to be confirmed by observation, see RESEARCH.md decision 1). (S9 gives only fixed absolute offsets, no BIR meaning.)
- Type 1 bus-number register offsets (primary, secondary, subordinate).
- Open Firmware Interrupt Mapping practice: exact interrupt-map key encoding for PCI (child unit address + pin); whether pin 0 means no interrupt.
- msi-map and msi-parent semantics, and bus-range binding in pci-host-bridge.yaml (not read).
- GICv2m frame: the offsets of MSI_TYPER, MSI_SETSPI_NS and MSI_IIDR, the MSI_TYPER field positions, and the exact device write address (values withheld: seen only in source-code snippets; to be confirmed by observation, see RESEARCH.md decision 1). That a write of an SPI number to MSI_SETSPI_NS raises that SPI is stated in SBSA 3.1 (S4).
- QEMU virt host bridge specifics (bus count, device placement, interrupt-map) — not read.

## Sources (summary)
- S1 dt-schema host-generic-pci.yaml (undated Linux-tree copy): ECAM formula text, reg, ranges, dma-coherent and msi-parent rules.
- S2 Arm BSA 1.0C DEN0094C (2020-2022): ECAM table 22, all-1s reads, handover, MSI edge-triggered, GICv2m/SPI table, legacy level SPIs.
- S3 Arm SBSA 6.1 DEN0029E (2020): excerpt only, cited for TOC.
- S4 Arm SBSA v3.1 DEN0029A (Feb 2017), unofficial mirror: GICv2m MSI_SETSPI_NS, SPI maximum 988, legacy SPIs.
- S5 IEEE 1275 PCI Binding Rev 2.1 (1998): phys.hi layout, space codes, BAR probing, interrupts 1-4, bus-range.
- S6 Devicetree spec v0.3 (2016-2017): ranges and interrupt-map sections.
- S7 Linux-tree pci.txt binding (undated page): BDF form of phys.hi, ARI note.
- S8 AMD PG213 (undated web doc): Type 0 header offsets.
- S9 AMD PG195 (undated web doc): MSI-X entry layout, mask bit, default masked, enable-before-table.
- S10 Microsoft PCI_COMMON_CONFIG (2024-02-22): field names only.
- S11 Wikipedia PCI configuration space (undated): BAR bits, absent value, capability walk (secondary).
- S12 BSDCan 2007 paper (Baldwin): INTx swizzle formula and example (secondary).
- S13 Intel 13th Gen datasheet (07/13/2023): page opened, value not reached.
