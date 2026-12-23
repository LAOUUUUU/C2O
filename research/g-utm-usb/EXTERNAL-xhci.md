# External research: xHCI (USB 3 host controller) for C2O
**Date:** 2026-12-23 (revision 2, gaps closed where the spec text was read)

Clean-room scope: Intel's xHCI Rev 2.0 spec PDF, Intel's xHCI Adopters Agreement form, and the Intel USB specifications page only. No Linux, BSD, QEMU, EDK2, Haiku, SerenityOS, Redox, TinyUSB, GitHub code or OSDev wiki pages were opened. Search results listed an OSDev wiki page, a Scribd copy labelled "Revision 1.2b Intel Confidential", and archive.org items; none was opened or used. Page numbers are printed page numbers, which equal the PDF page numbers in the Rev 2.0 file.

## Key findings

### 1. Newest revision and licence
- Newest revision found: **xHCI Revision 2.0, Document 868296, October 2025** (cover). Intel's page shows 2026-02-06. Rev 1.2c (Doc 868295) is also listed; not opened. Source: https://cdrdv2-public.intel.com/868296/xHCI__Rev2.0.pdf (read).
- Licence (not re-checked in this pass, per coordinator): spec p.2 grants no IP licence and refers to Intel for licensing. The Adopters Agreement form (intel.es copy, footer 12.08.08) grants a royalty-free patent licence only to signing Adopters, conditioned on a reciprocal licence (s.3.1). Open question for legal review, not a settled conclusion. The intel.com agreement page redirected and was not read.

### 2. Register map (chapter 5, p.439 onward)
Capability registers (Base + offset, all RO, p.439-451):
| Offset | Name | Size | Key fields |
|---|---|---|---|
| 00h | CAPLENGTH | 8 | Offset to operational registers (p.440) |
| 02h | HCIVERSION | 16 | BCD; 0100h = 1.0.0 (p.440-441). Rev 2.0 would be 0200h (derived) |
| 04h | HCSPARAMS1 | 32 | 7:0 MaxSlots (1-255); 18:8 MaxIntrs; 31:24 MaxPorts (p.441) |
| 08h | HCSPARAMS2 | 32 | 3:0 IST; 7:4 ERST Max (entries = 2^ERSTMax); 25:21 Max Scratchpad Bufs Hi; 26 SPR; 31:27 Max Scratchpad Bufs Lo (p.442-443) |
| 0Ch | HCSPARAMS3 | 32 | 7:0 U1 exit latency; 31:16 U2 exit latency (p.443) |
| 10h | HCCPARAMS1 | 32 | 0 AC64; 1 BNC; 2 CSZ (1 = 64-byte contexts); 3 PPC; 4 PIND; 5 LHRC; 15:12 MaxPSASize; 31:16 xECP (dword offset from Base) (p.444-446) |
| 14h | DBOFF | 32 | 31:2 dword offset; 1:0 reserved (p.447) |
| 18h | RTSOFF | 32 | 31:5 byte offset (p.448) |
| 1Ch | HCCPARAMS2 | 32 | 0 U3C; 1 CMC; 2 FSC; 3 CTC; 4 LEC; 5 CIC; 7 ETC_TSC; 8 GSC; 9 VTC (p.448-450) |

Operational registers (Operational Base + offset; read 32-bit, RMW for partial writes, p.452):
- **USBCMD 00h** (p.453-457): bit 0 R/S; bit 1 HCRST; bit 2 INTE; bit 3 HSEE; bit 7 LHCRST; bit 8 CSS; bit 9 CRS; bit 10 EWE; bit 13 CME; bit 17 ETSE; bit 18 ECCE.
- **USBSTS 04h** (p.458-460): bit 0 HCH (RO); bit 2 HSE (RW1C); bit 3 EINT (RW1C); bit 4 PCD (RW1C); bit 8 SSS; bit 9 RSS; bit 10 SRE (RW1C); bit 11 CNR (RO); bit 12 HCE (RO). Reset value 00000001h.
- **PAGESIZE 08h** (p.461): bit n set = page size 2^(n+12); bit 0 = 4 KB.
- **DNCTRL 14h** (p.461): bits 15:0 notification enables; dword writes.
- **CRCR 18h, 64-bit** (p.462-464): bit 0 RCS; bit 1 CS; bit 2 CA; bit 3 CRR (RO); bits 63:6 pointer; 64-byte aligned.
- **DCBAAP 30h, 64-bit** (p.464-465): bits 63:6 pointer; 64-byte aligned.
- **CONFIG 38h** (p.465-466): bits 7:0 MaxSlotsEn; bit 8 U3E; bit 9 CIE. Do not change MaxSlotsEn while running (p.466).
- **PORTSC at 400h + 10h*(n-1)** (p.466-477): bit 0 CCS (RO); bit 1 PED (RW1CS, cannot be set by SW); bit 4 PR (RW1S); bits 8:5 PLS; bit 9 PP; bits 13:10 Port Speed; bits 15:14 PIC; bit 16 LWS; bit 17 CSC (RW1CS); bit 18 PEC (USB2); bit 19 WRC (USB3); bit 20 OCC; bit 21 PRC; bit 22 PLC; bit 23 CEC (USB3); bit 24 CAS; bit 31 WPR (RW1S, USB3). Change bits cleared by writing 1. If PPC = 1, wait 20 ms after PP (p.467).
- **PORTPMSC 404h**, **PORTLI 408h**, **PORTHLPMC 40Ch**, **PORTEXSC 410h** (p.481-489): register maps read; PORTLI and PORTHLPMC field tables not read in detail.

Runtime registers (Runtime Base + offset, p.490-498):
- **MFINDEX 0000h** (RO): bits 13:0; advances per 125 µs while R/S = 1 (p.491).
- **Interrupter n at 20h + 32*n** (p.492-496):
  - **IMAN 00h**: bit 0 IP (RW1C); bit 1 IE.
  - **IMOD 04h**: bits 15:0 IMODI (250 ns units; default 4000 = 1 ms); bits 31:16 IMODC.
  - **ERSTSZ 08h**: bits 15:0 segment count. Primary cannot be 0.
  - **ERSTBA 10h, 64-bit**: bits 63:6; writing it starts the event ring.
  - **ERDP 18h, 64-bit**: bits 2:0 DESI; bit 3 EHB (RW1C); bits 63:4 pointer.

Doorbells (section 4.7, p.190; register p.498): up to 256 dword registers at DBOFF + 4*n. Bits 7:0 DB Target; bits 31:16 DB Task ID (Fig 5-31). Doorbell 0 = host controller command (target 0 only). Doorbells 1-255 = device slots; target = endpoint DCI (or stream). Software must not write a doorbell for a Disabled slot. Writing one for a Disabled endpoint should produce an Endpoint Not Enabled event (p.190-191). The xHC ignores doorbells for endpoints in Halted or Error state (p.191). Doorbell registers return no information when read (p.190).

### 3. Initialisation order (p.106-108; scratchpad p.390; power p.396-397)
1. After chip reset, wait for USBSTS.CNR = 0 before touching Operational or Runtime registers (p.107).
2. Optional reset: USBCMD.HCRST = 1, wait for it to clear. Software shall not set HCRST while HCH = 0 (p.454).
3. Program CONFIG.MaxSlotsEn (p.107).
4. **Scratchpad (p.390, section 4.20)**: (a) read Max Scratchpad Bufs Hi/Lo from HCSPARAMS2 (count = Hi<<5 | Lo); (b) allocate an array with that many entries; (c) write its base to DCBAA entry 0; (d) for each entry allocate one PAGESIZE-aligned buffer, clear it to 0, and write its address into the array. Software shall allocate scratchpads **before** setting R/S = 1. Software shall not read or write the buffers. Contents must survive D3cold if SPR = 1 (p.391).
5. Program DCBAAP (p.107).
6. Program CRCR with the command ring pointer and RCS (p.107, p.463).
7. Interrupts (p.107-108): MSI-X table entry 0 set and enabled; per interrupter: ERST, ERSTSZ, ERDP, ERSTBA, IMOD, IE in IMAN; INTE in USBCMD. Interrupts are optional (footnote 7).
8. Set USBCMD.R/S = 1 (p.108).

**Power and reset rules (section 4.23.1, p.396-397):** Aux Power registers reset on initial power-up or on HCRST = 1 (USB Legacy Support registers are an exception). Core-well memory registers reset on Chip Hardware Reset, HCRST = 1, or D3hot to D0. After power-on or HCRST, all Operational and Runtime registers return to default (sections 5.4 and 5.5). After LHCRST, only the registers outside the Aux well reset. Core well PCI config resets on system reset or D3hot to D0.

Extended capabilities (p.592-598): list starts at Base + 4*xECP (HCCPARAMS1 bits 31:16). ID in bits 7:0; next pointer in dwords in bits 15:8. Table 7-2 (p.592-593): ID 1 USB Legacy Support, ID 2 Supported Protocol, ID 3 Extended Power Management, ID 5 or 17 MSI/Extended MSI (one required for non-PCI), ID 10 Debug Capability, ID 18 USB3 Tunnelling.
- **USB Legacy Support (ID 1)** (p.594-596): USBLEGSUP at xECP+00h: bit 16 HC BIOS Owned (RW), bit 24 HC OS Owned (RW). Handoff: system software sets OS Owned; ownership taken when OS Owned reads 1 and BIOS Owned reads 0 (p.595). USBLEGCTLSTS at xECP+04h: SMI enables (bits 0, 4, 13-15) and RW1C status (bits 29-31) (p.596). No timeout value in text read.
- **Supported Protocol (ID 2)** (p.597-603): offset 00h: ID 7:0, next 15:8, minor 23:16 BCD, major 31:24 BCD (USB2 = 02h, USB3.0 = 03h 00h, USB3.1 = 03h 10h, USB3.2 = 03h 20h). Offset 04h: name string "USB " (20425355h). Offset 08h: compatible port offset 7:0 (1-based), port count 15:8, protocol defined 27:16, PSIC 31:28. Offset 0Ch: protocol slot type 4:0. Offset 10h onward: PSI dwords, count PSIC.
  - **PSI dword (p.599-600)**: PSIV 3:0 (speed ID; 0 reserved); PSIE 5:4 (0 bit/s, 1 kb/s, 2 Mb/s, 3 Gb/s); PLT 7:6 (0 symmetric, 2 asymmetric Rx, 3 asymmetric Tx); PFD 8 (full duplex); LP 15:14 (0 SuperSpeed, 1 SuperSpeedPlus, 2 Gen T); PSIM 31:16 mantissa. Rate = PSIM × 10^(3×PSIE) bit/s.
  - **Default speed mapping** (table 7-13, p.603; used when PSIC = 0): USB2 speed ID 1 = Full speed 12 Mb/s, 2 = Low speed 1.5 Mb/s, 3 = High speed 480 Mb/s. Applies to PORTSC Port Speed for USB2 ports. USB3 ports with PSIC = 0 are not described by table 7-13 (only USB2 and USB3 use it; USB3 default mapping is not in the text read).
  - Port numbers in one capability must not overlap another; "USB" name in the PSI LP field depends on major revision (p.600, p.602).

### 4. TRB format, rings, events, commands (chapter 6 and section 4.9)
- TRB = 4 dwords, 16-byte aligned (p.535). Dword 3 bit 0 = cycle bit; bits 15:10 = TRB type (p.536, p.577, p.586-587).
- **Normal (1)** (p.536-538): dwords 0-1 buffer pointer (or immediate data if IDT). Dword 2: 16:0 transfer length, 21:17 TD size, 31:22 interrupter target. Dword 3: bit 1 ENT, bit 2 ISP, bit 3 NS, bit 4 CH, bit 5 IOC, bit 6 IDT, bit 9 BEI.
- **Setup Stage (2)** (p.538): bmRequestType, bRequest, wValue, wIndex, wLength in dwords 0-1; transfer length 8; bits 17:16 TRT; IDT = 1 in the spec's example (p.111). Data (3) and Status (4) Stage layouts: Normal-style (partly read, unverified).
- **Link (6)** (p.577-578): dwords 0-1 segment pointer (16-byte aligned); dword 3: bit 0 C, bit 1 TC, bit 4 CH, bit 5 IOC.
- **Event Data (7)** (p.579-580): dwords 0-1 event data; dword 2 bits 31:22 interrupter target; dword 3: bit 0 C, bit 1 ENT, bit 4 CH, bit 5 IOC, bit 9 BEI, bits 15:10 type.
- **No Op (8)** (p.549-550): dword 3 bit 0 C, bits 15:10 type.
- **Transfer Event (32)** (p.548-549): dwords 0-1 TRB pointer (or event data if ED = bit 2 of dword 3); dword 2 bits 23:0 residual length, bits 31:24 completion code; dword 3: bit 0 C, bit 2 ED, bits 15:10 type, bits 20:16 endpoint ID, bits 31:24 slot ID.
- **Command Completion Event (33)** (p.550-551): dwords 0-1 command TRB pointer (bits 63:4); dword 2 bits 23:0 command completion parameter, bits 31:24 completion code; dword 3: bit 0 C, bits 15:10 type, bits 23:16 VF ID, bits 31:24 slot ID. Primary event ring receives all command completion events (p.550).
- **Port Status Change Event (34)** (p.552-553): dword 0 bits 31:24 port ID (root port number); dword 2 bits 31:24 completion code (always Success); dword 3: bit 0 C, bits 15:10 type. Generated on a 0-to-1 change of any PSCEG bit (CSC, PEC, OCC, etc.). Primary ring only (p.552).
- **Command TRBs** (p.559-576), all dword 3 bit 0 = C and bits 15:10 = type:
  - **No Op (23)** (p.560): nothing else set.
  - **Enable Slot (9)** (p.560-561): bits 20:16 Slot Type. Returns slot ID in the completion event.
  - **Disable Slot (10)** (p.561-562): dword 3 bits 31:24 slot ID.
  - **Address Device (11)** (p.562-563): dwords 0-1 input context pointer (bits 63:4, 16-byte aligned); dword 3: bit 9 BSR (0 = send SET_ADDRESS), bits 31:24 slot ID.
  - **Configure Endpoint (12)** (p.563-564): dwords 0-1 input context pointer; dword 3: bit 9 DC (deconfigure; input context ignored), bits 31:24 slot ID.
  - **Evaluate Context (13)** (p.565): same layout as Address Device, without BSR use.
  - **Reset Endpoint (14)** (p.565): dword 3: bit 9 TSP, bits 20:16 endpoint ID, bits 31:24 slot ID.
  - **Stop Endpoint (15)** (p.566): dword 3: bit 23 SP (suspend), bits 20:16 endpoint ID, bits 31:24 slot ID.
  - **Set TR Dequeue Pointer (16)** (p.567-568): dwords 0-1 new TR dequeue pointer (bits 63:4) with DCS in bit 0 and SCT in bits 3:1; dword 2 bits 31:16 stream ID; dword 3 bits 20:16 endpoint ID, bits 31:24 slot ID.
  - **Reset Device (17)** (p.568-569): dword 3 bits 31:24 slot ID.
  - **Force Event (18)**, **Negotiate Bandwidth (19)**, **Set LTV (20)**, **Get Port Bandwidth (21)**, **Force Header (22)**, **Get/Set Extended Property (24/25)**: optional; only the first few layouts were read (p.569-571).
- **Completion codes (table 6-90, p.581-585)**: 1 Success; 2 Data Buffer; 3 Babble; 4 USB Transaction; 5 TRB Error; 6 Stall; 7 Resource; 8 Bandwidth; 9 No Slots Available; 10 Invalid Stream Type; 11 Slot Not Enabled; 12 Endpoint Not Enabled; 13 Short Packet; 14 Ring Underrun; 15 Ring Overrun; 16 VF Event Ring Full; 17 Parameter; 18 Bandwidth Overrun; 19 Context State; 20 No Ping Response; 21 Event Ring Full; 22 Incompatible Device (fatal to slot; send Disable Slot); 23 Missed Service; 24 Command Ring Stopped; 25 Command Aborted; 26 Stopped; 27 Stopped - Length Invalid; 36 Split Transaction; 37-191 reserved; 192-223 vendor error; 224-255 vendor info.
- **Ring rules (section 4.9.2, p.202-204)**: the producer writes its Producer Cycle State into each TRB it enqueues; the consumer (xHC for transfer and command rings) processes a TRB only when the TRB cycle bit equals its Consumer Cycle State (CCS). Link TRB with TC = 1 toggles the producer PCS and the consumer CCS when passed. Empty = dequeue equals enqueue. Software treats the ring as full when advancing enqueue would make it equal dequeue. Software must not change TRBs in the consumer-owned region (p.204 note). Shrinking: only Link TRBs software owns may be changed (p.212 area, section 4.9.2.4).
- **Command ring (section 4.9.3, p.211)**: same as transfer rings, except: CRCR write while CRR = 0 sets the initial dequeue pointer and CCS from RCS; a doorbell 0 write starts processing; no multi-TRB TDs.
- **Event ring (section 4.9.4, p.212-215)**: xHC is producer with PCS (starts at 1, toggles on wrap). Software is consumer with CCS (starts at 1, toggles on wrap). Software processes an event when its cycle bit equals CCS; when it sees a mismatch, it stops and waits for an interrupt. Software writes ERDP to the address of the last processed event, which also clears EHB (p.214). The ERST is a circular list; xHC may prefetch the next ERST entry. Full-check state machine (figure 4-12, p.215): event ring is full when ERDP points at the next segment's start and the xHC would overwrite; xHC then writes a Event Ring Full Error event. Rules before ERSTBA write: ERST entries initialised, ERSTSZ set, ERDP set to ERST(0).BaseAddress (p.214). Segment size must be at least 16.
- **Event handling order**: consumer must not treat an event as valid until its cycle bit matches CCS (p.212).
- **Doorbell ordering**: the spec text read (sections 4.7 p.190-191, 4.9.2-4.9.4 p.202-215) does not state a memory-barrier or write-before-doorbell rule. The enqueue and cycle-bit ordering rule is not explicitly stated there. Treat as unverified; a barrier before the doorbell write is the conservative choice (this is my suggestion, not a spec rule).

### 5. Enumerating a device (section 4.3, p.109-116; chapter 6)
- After attach: USB3 ports advance to Polling then Enabled by themselves (CSC set; PED = 1; PR = 0; PLS = U0) (p.110). USB2 ports are Disabled after attach and need software reset (p.110).
- **USB2 reset**: PR = 1, wait for PRC = 1 (p.113-114). On completion: PED = 1, PR = 0, PLS = U0 (p.111). Port speed valid after reset (p.468).
- **USB3 port**: warm reset (WPR) or hot reset (PR) for error recovery (p.469, p.475).
- Enable Slot (p.114): wait for its completion event; the event's slot ID selects the device.
- Slot init (p.114-115): zeroed input context; A0 and A1 set; Route String = 0 for root-port devices; Root Hub Port Number = port; Context Entries = 1; EP0 control, DCS = 1, CErr = 3, MaxPStreams = 0; EP0 ring set; DCBAA[slot] = output context.
- Address Device (p.116): BSR = 0 sends SET_ADDRESS; slot moves Enabled to Addressed.
- EP0 max packet default (p.111, p.523): LS 8, HS 64, SS 512. FS is read from bMaxPacketSize0 (the first 8-byte descriptor read). Then Evaluate Context with A1 to fix the real size.
- Configure Endpoint (p.116, layout p.563-564): add flags per DCI; then SET_CONFIGURATION.
- **Contexts**: CSZ = 0 uses 32-byte, CSZ = 1 uses 64-byte contexts (p.511, p.530). Device Context: entry 0 slot, entries 1-31 endpoint DCI 1-31. Input Context: entry 0 Input Control Context, entry 1 slot, entries 2-32 endpoint DCI 1-31 (p.529).
- **Input Control Context (p.531)**: dword 0 bits 31:2 Drop flags D2-D31 (bits 1:0 RsvdZ); dword 1 bits 31:0 Add flags A0-A31 (A0 = slot, A1 = EP0). dword 7: Configuration Value, Interface Number, Alternate Setting (bit positions from figure 6-6 only).
- **Slot Context (p.512-516)**: DW0 19:0 route string; 23:20 speed; 25 MTT; 26 hub; 31:27 Context Entries. DW1 15:0 max exit latency and 23:16 root hub port number and 31:24 number of ports (positions from figure 6-2). DW2 7:0 parent hub slot ID, 15:8 parent port number, 17:16 TTT, 31:22 interrupter target (TTT and interrupter target from tables; the other two from figure 6-2). DW3 7:0 USB device address, 31:27 slot state (0 Disabled/Enabled, 1 Default, 2 Addressed, 3 Configured).
- **Endpoint Context (p.518-523)**: DW0 2:0 EP state (0 Disabled, 1 Running, 2 Halted, 3 Stopped, 4 Error); 9:8 Mult; 14:10 MaxPStreams; 15 LSA; 23:16 Interval; 31:24 Max ESIT Payload Hi. DW1 2:1 CErr; 5:3 EP type (0 not valid, 1 Isoch OUT, 2 Bulk OUT, 3 Interrupt OUT, 4 Control, 5 Isoch IN, 6 Bulk IN, 7 Interrupt IN); 7 HID; 15:8 max burst; 31:16 max packet size (bytes). DW2-3 TR dequeue pointer (63:4) and DCS (bit 0). DW4 15:0 average TRB length (8 for control, p.523); 31:16 Max ESIT Payload Lo.
- **Interval (table 6-12, p.526, footnote 119)**:
  - FS/LS interrupt: bInterval 1-255 ms. Context Interval = floor(log2(8 × bInterval)); valid 3-10. Footnote says round down to base-2 multiple of bInterval × 8 (my reading).
  - FS isochronous: bInterval 1-16. Context Interval = bInterval + 2; valid 3-18 (my derivation from 2^(bInterval-1) ms).
  - SS, SSP, HS interrupt or isochronous: bInterval 1-16. Context Interval = bInterval - 1; valid 0-15 (2^(bInterval-1) × 125 µs).
  - SS/SSP bulk and control: Interval not used (p.525).
- Max Burst (p.524): HS isoch/interrupt = bits 12:11 of wMaxPacketSize; SS = bMaxBurst; LS/FS = 0; HS bulk/control = 0.

### 6. Interrupters (section 4.17, p.330-339)
- Each interrupter has IMAN, IMOD, ERST and ERDP (p.492-496). Primary is interrupter 0 and cannot be disabled (p.495).
- Interrupt IP set when IE = 1, IMODC = 0, event ring not empty, and EHB = 0 (p.333-334). After delivery, IMODC reloads with IMODI.
- **EHB** (p.334, p.497): set when IP is set; software clears it by writing ERDP. Driver flow: read IMAN, clear IP (RW1C), write ERDP with the last processed event address (clears EHB), process events until cycle mismatch.
- IP clear without MSI/MSI-X: write 1, then a read to flush posted writes (p.494).
- EINT = OR of IP transitions (p.459-460).
- **IMOD formula (resolved as far as the spec allows)**: section 4.17.2 (p.333) and section 5.5.2.2 (p.494) both give an example that matches interval = 250 ns × IMODI: IMODI 512 gives 128 µs (p.333); IMODI 500 gives 125 µs (p.494). Maximum rate 8000/s is stated (p.333, p.494). The printed formulas contain a stray "-1": p.333 prints "Interrupts/sec = (250×10^-9 sec × IMODI) -1", and p.495 prints "inter-interrupt interval = (250×10^-9sec × interrupts/sec) -1". p.494 prints "interrupts/sec = 1/(250×10^-9sec × Interval)" with no -1. Conclusion: use interval = 250 ns × IMODI and rate = 1 / interval. The spec's own formulas are inconsistent; the examples are the reliable part.

### 7. Memory and ordering rules
- AC64 (HCCPARAMS1 bit 0): 0 = xHC uses 32-bit pointers, high 32 bits of 64-bit fields ignored (p.445).
- Alignments: DCBAA 64 B (p.465); device context 64 B (p.510); command ring 64 B (p.464); TRBs 16 B (p.535); TR dequeue pointer 16 B (p.522); ERST entries 64 B, segment base 64 B (p.590); ERST table rounded to 64 B in allocation (p.496); scratchpad buffers PAGESIZE aligned (p.390, p.510); input context contiguous within a page (p.530); extended property context 64 B (p.535); address/configure/evaluate input context pointers 16 B (p.562-564).
- Data buffer not across 64 KB (p.535). Command data buffers not across PAGESIZE (p.560).
- Ring ownership: consumer-owned TRBs must not be modified by the producer (p.204 note).
- Doorbell and register access: doorbell dword accesses (p.498); operational and runtime registers 32-bit (p.452, p.490); Qword pointer writes as one Qword or low dword first (p.490-491).
- Barrier/ordering before doorbell: not stated in the text read (see section 4).

### 8. Errors and recovery
- **Stall** (section 4.10.2.1, p.229-230): on STALL PID the xHC removes the ring from the schedule, sets EP state Halted, and posts a Transfer Event with completion code Stall Error (p.229). Recovery is two steps (p.229): (1) software sends Reset Endpoint (TRB p.565, command p.158-161); after success the endpoint is Stopped; the next doorbell moves it to Running. (2) software recovers the pipe on the device (non-control: CLEAR_FEATURE(ENDPOINT_HALT) on the control pipe; control: device accepts the next SETUP, or reset the device) (p.230). Note: the spec cross-reference "section 4.11.4.7" for Reset Endpoint is a broken pointer; the correct text is section 4.6.8.
- **Reset Endpoint (4.6.8, p.158-161)**: if EP not Halted, the command fails with Context State Error. TSP = 0 resets the data toggle or sequence number and invalidates cached TDs; TSP = 1 keeps them and retries the last transaction on next doorbell. EP state becomes Stopped. Completion Success; Slot Not Enabled if slot never enabled; Context State Error if slot not Default/Configured/Addressed. Follow with Set TR Dequeue Pointer (p.159) to restart at a chosen TRB; required for control endpoints to point at a Setup TD (p.161).
- **Set TR Dequeue Pointer (4.6.10, p.171-173)**: only valid when EP state is Error or Stopped (else Context State Error). Copies new pointer and DCS into the endpoint (or stream) context; for streams, checks stream ID (TRB Error if invalid); completion Success.
- **Stop Endpoint (4.6.9, p.162-170)**: layout read (p.566); procedure text not read beyond the slot-state checks (p.162-170 partly unread).
- **Transaction errors (4.10.2.3, p.231)**: CRC/DPP error, bad PID and timeout are retried up to CErr; then USB Transaction Error and endpoint Halted. Babble gives Babble Detected Error with no retry (Table 4-5, p.231). Isoch endpoints do not halt on these errors (p.228).
- **TRB Error (4.10.2.2, p.230)**: bad TRB fields; xHC may assert HCE in driver-debug cases (footnote 29, p.230).
- **Disconnect**: PORTSC CSC with CCS = 0 (p.472). Software disables the slot with Disable Slot (p.561; procedure 4.4 p.121 not read). Completion code 22 Incompatible Device is fatal for a slot (p.583).
- **HSE** (USBSTS bit 2, p.459, p.455): with HSEE = 1, assert out-of-band error. Section 4.10.2.6 not read.
- **HCE** (USBSTS bit 12, p.460): internal error; software resets and reinitialises the controller (section 4.24.1, p.415, not read).
- **Halt**: clear R/S; halt within 16 ms (p.454, p.457). Stop endpoints and command ring first to avoid lost work (p.457).

## Current best practices
- Read CAPLENGTH, HCSPARAMS1/2, HCCPARAMS1, then the xECP list. Size structures from MaxSlots, MaxIntrs, and CSZ.
- Allocate scratchpads before R/S = 1 (p.390).
- Hand over from BIOS through USBLEGSUP before reset (p.595).
- Use one interrupter first; poll if MSI-X is not ready (footnote 7).
- For stall recovery, always do Reset Endpoint then Set TR Dequeue Pointer, then CLEAR_FEATURE on the device.

## Breaking changes / gotchas
- Rev 2.0 (Oct 2025) differs from the 1.x family many references describe. Check field-level differences against Rev 2.0 before coding.
- HCCPARAMS2 bits 11-12 are USB 2.0 DIC and eUSB2V2 in xHCI 1.2 (p.450 red note).
- RW1C bits (USBSTS, IMAN.IP, ERDP.EHB, PORTSC change bits) clear by writing 1; a read-modify-write that writes back read-set bits clears them.
- PED cannot be set by writing 1 (p.468); reset with PR.
- Doorbell writes must be dword-wide (p.498).
- Event ring consumer must write ERDP after processing, or the xHC may think the ring is full (p.212-214).
- IMOD formula text in the spec contains a stray "-1" (see section 6).
- Spec cross-reference error: section 4.10.2 cites "4.11.4.7" for Reset Endpoint; the correct section is 4.6.8 (p.229).

## Still unverified (closed items moved out)
- Stop Endpoint procedure text (section 4.6.9, p.162-170): only the TRB layout was read.
- Enable Slot (4.6.3, p.135-137), Disable Slot (4.6.4, p.137), Address Device procedure (4.6.5, p.138-142), Configure Endpoint procedure (4.6.6, p.143-154), Evaluate Context procedure (4.6.7, p.155-157): TRB layouts read in chapter 6; procedure text not read.
- Doorbell ordering / memory-barrier rule before doorbell and cycle-bit write ordering: not stated in sections 4.7, 4.9.2-4.9.4 read. Not found.
- Interrupter pin (INTx) details (section 4.17.3, p.337-338): not read.
- MSI-X capability layout (section 5.2.8, p.436-438): not read.
- Power-on timing values beyond the rules at p.396-397: not read.
- Host Controller Error recovery (section 4.24.1, p.415): not read.
- Slot Context DW1/DW2 sub-field positions come from figure 6-2, not from field tables.
- Configuration Value / Interface / Alternate Setting bit positions in the Input Control Context: from figure 6-6 only.
- Negotiate Bandwidth, LTV, Get Port Bandwidth, Force Header, Get/Set Extended Property procedures and layouts (optional, p.569-571 partly read).
- PORTLI and PORTHLPMC field tables (p.486-488).
- FS default EP0 max packet beyond "read bMaxPacketSize0".
- Whether the Adopters Agreement applies to non-commercial implementers (licence, excluded by coordinator).
- Rev 1.2c differences: not opened.

## Sources
- https://cdrdv2-public.intel.com/868296/xHCI__Rev2.0.pdf: xHCI Rev 2.0 Requirements Specification, cover "October 2025", Doc 868296. Read in this pass: pp. 390-391, 396-397, 158-161, 171-173, 190-191, 202-204, 211-215, 228-231, 548-553, 559-571, 593, 599-603; earlier pass: pp. 1-13, 83-88, 106-116, 439-498, 510-531, 535-538, 548-549, 577-598.
- https://www.intel.com/content/www/us/en/content-details/868296/extensible-host-controller-interface-for-universal-serial-bus-xhci-requirements-specification-r2-0.html: page metadata, 2026-02-06 (earlier pass).
- https://www.intel.com/content/www/us/en/products/docs/io/universal-serial-bus/universal-serial-bus-specifications.html: Intel USB specification list (earlier pass).
- https://www.intel.es/content/dam/www/public/us/en/documents/technical-specifications/xhci-adopters-agreement.pdf: xHCI Adopters Agreement form, footer 12.08.08 (earlier pass; licence, not re-checked here).
