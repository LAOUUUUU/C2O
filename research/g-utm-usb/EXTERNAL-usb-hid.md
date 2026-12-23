# External research: USB and HID needs for C2O (keyboard, mouse, absolute tablet)
**Date:** 2026-12-23 (revision 2: gaps closed)

Scope and clean-room rule: usb.org PDFs, learn.microsoft.com, qemu.org/docs and docs.getutm.app only. The USB 2.0 ZIP was not fetched. No source code and no code-derived pages were opened. No search snippet showed code from a disallowed source.

Page convention: "p." is the printed page. HID 1.11 PDF index = printed + 10 for the body. HUT 1.12 printed = PDF index. HUT 1.22 PDF index = printed + 1.

Reading method: usb.org PDFs come back from the fetch tool as compressed binaries, so I read the pages as images with the Read tool.

## Closed in revision 2 (moved out of Unverified)
- Setup packet layout and bmRequestType bits (MS control-transfer page, updated 2025-04-09; HID 1.11 §7.2 p.50).
- Device descriptor layout (MS device-descriptor page, updated 2025-07-18; field sizes sum to 18 bytes).
- Configuration descriptor fields and the two-step length read (MS configuration page, updated 2025-07-18).
- Interface descriptor fields, zero-based numbers, class/subclass/protocol (MS configuration page; HID App. E p.67-68).
- Endpoint descriptor fields and bit layout (MS configuration page; HID App. E p.68-69 for interval units).
- String descriptor request rules (MS string-descriptor page, updated 2025-07-18).
- Standard bRequest values GET_DESCRIPTOR (0x06) and SET_DESCRIPTOR (0x07) (MS page; HID p.50).
- The 8-byte first read and how bMaxPacketSize0 sits in it (MS control-transfer page, worked example).
- Logical Minimum/Maximum sign rule (HID 1.11 §5.8, p.19).
- Appendix E keyboard descriptors (HID 1.11 p.66-69).
- Boot-button and Button page usages (HUT 1.12 §12, p.67).
- HUT 1.12 keyboard rows 0x87-0xB6 (HUT 1.12 p.57-58).
- Newer HUT check (HUT 1.13 and 1.22, see below).
- Licence wording of the newer HUT (HUT 1.22 p.4).
- Capture decode and comparison (see below).

## Key findings

### 1. Standard requests and enumeration (USB 2.0 Chapter 9)
Partly closed through learn.microsoft.com. Chapter 9 text itself was not read.
- **Setup packet (8 bytes):** bmRequestType (1 byte, offset 0), bRequest (1 byte, offset 1), wValue (2 bytes, offset 2), wIndex (2 bytes, offset 4), wLength (2 bytes, offset 6). The MS worked example is GET_DESCRIPTOR(device): bmRequestType 0x80, bRequest 0x06, wValue 0x0100, wIndex 0, wLength 0x12. (MS control-transfer page, updated 2025-04-09, "How to Send a USB Control Transfer", setup transaction section; HID 1.11 §7.2 p.50 gives the same offsets.)
- **bmRequestType bits (MS page):** D7 = direction (1 = device to host); D6-D5 = type (0 standard, 1 class, 2 vendor); D4-D0 = recipient (0 device, 1 interface, 2 endpoint, 3 other). The MS page states the D7 and D6-5 meanings; the D4-0 recipient values come from the same section's list of recipients (device, interface, endpoint) and from HID §7.2 (interface = 1 for class requests).
- **Default endpoint (MS page):** address 0; active as soon as the connection is made, before any configuration is selected. Max packet size: 8 bytes low speed, 64 bytes full and high speed, 512 bytes SuperSpeed. Bus time reserved for control transfers: 10% (low/full), 20% (high/SuperSpeed).
- **Device descriptor (MS device-descriptor page, updated 2025-07-18; sizes from the MS table, offsets derived from them):**
  - bLength 1 (0), bDescriptorType 1 (1), bcdUSB 2 (2), bDeviceClass 1 (4), bDeviceSubClass 1 (5), bDeviceProtocol 1 (6), bMaxPacketSize0 1 (7), idVendor 2 (8), idProduct 2 (10), bcdDevice 2 (12), iManufacturer 1 (14), iProduct 1 (15), iSerialNumber 1 (16), bNumConfigurations 1 (17). Total 18 bytes.
  - bcdUSB 0x0200 means USB 2.0 (MS page). bDeviceClass 0 means the class is in each interface (MS page).
  - The device must not change its device descriptor during a connection (MS page).
- **Safe first read (MS control-transfer page, worked example):** request 8 bytes first. Byte 7 of that reply is bMaxPacketSize0. Then request the rest in packets of that size. The MS example reads 18 bytes as 8 + 8 + 2 on an 8-byte default endpoint, and toggles DATA0/DATA1 between packets.
- **Configuration descriptor (MS configuration page, updated 2025-07-18):**
  - Fields: bLength, bDescriptorType, wTotalLength (total size including interfaces and endpoints), bNumInterfaces, bConfigurationValue (number used by SET_CONFIGURATION), iConfiguration, bmAttributes (bit mask: remote wake-up, self-powered/bus-powered), MaxPower (power limit; see gotcha below).
  - Two-step read: read the 9-byte header first, take wTotalLength, then request the full length.
- **Interface descriptor (MS configuration page; HID App. E p.67-68):** bInterfaceNumber and bAlternateSetting are zero-based. Also bNumEndpoints, bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface. The device returns interfaces ordered by bInterfaceNumber and then by bAlternateSetting. Endpoint descriptors follow their interface.
- **Endpoint descriptor (MS configuration page; HID App. E p.68-69):**
  - bEndpointAddress: bits 3-0 endpoint number, bit 7 direction (1 = IN). Example from MS: 0x82 = IN endpoint 2.
  - bmAttributes: bits 1-0 transfer type (00 control, 01 isochronous, 10 bulk, 11 interrupt) (HID App. E p.68).
  - wMaxPacketSize: max bytes per transaction. Bits 12-11 give transactions per microframe (MS page).
  - bInterval: polling interval. HID App. E says it is in milliseconds for interrupt endpoints (p.69).
- **String descriptors (MS string page, updated 2025-07-18):** referenced by one-based index. Index 0 returns the list of language IDs, not a string. Request with the language ID in wIndex. Read the header first (bLength), then the full descriptor (the MS page describes the bLength two-step read). The strings are Unicode. The bytes are not described in more detail on this page.
- **Enumeration failures (MS case-study page, updated 2025-05-30):** a port reset timeout, a failed SET_ADDRESS, a failed or malformed device descriptor request, and a failed or malformed configuration descriptor request each make Windows mark the device as unknown. A stalled GET_DESCRIPTOR(device) on endpoint 0 stops enumeration.
- **SET_ADDRESS:** the client driver cannot send it. The stack handles it (MS page, table of requests).
- **Standard request names (MS control-transfer page, table):** CLEAR_FEATURE (§9.4.1), GET_CONFIGURATION (§9.4.2), GET_DESCRIPTOR (§9.4.3), GET_INTERFACE (§9.4.4), GET_STATUS (§9.4.5), SET_ADDRESS (§9.4.6), SET_CONFIGURATION (§9.4.7), SET_DESCRIPTOR (§9.4.8), SET_FEATURE (§9.4.9), SET_INTERFACE (§9.4.9), SYNCH_FRAME (§9.4.10). The numeric bRequest values are not on the MS page, except GET_DESCRIPTOR 0x06 and SET_DESCRIPTOR 0x07 (HID p.50).

### 2. HID class: descriptor, requests, boot protocol
**HID descriptor (§6.2.1, p.22; App. E.4 p.68):**
- Offset 0 bLength; 1 bDescriptorType (0x21); 2-3 bcdHID; 4 bCountryCode; 5 bNumDescriptors; 6 bDescriptorType of the next class descriptor (0x22 = Report); 7-8 wDescriptorLength.
- Optional extra class descriptors follow, each as a type byte and a 2-byte length.
- The spec's sample (App. E.4) gives bcdHID 0x101, shown as binary-coded decimal (2.10 = 0x210). That is an example, not a required value.

**Class requests (§7.2, p.50-54):**
- **GET_REPORT (0x01, mandatory, p.51):** bmRequestType 1010 0001; wValue = report type (high: 1 Input, 2 Output, 3 Feature) and report ID (low; 0 if none); wIndex = interface.
- **SET_REPORT (0x09, p.52):** bmRequestType 0010 0001; same wValue and wIndex. Used for LED output.
- **GET_IDLE (0x02, p.52):** bmRequestType 1010 0001; wValue = report ID; wLength 1.
- **SET_IDLE (0x0A, p.52-53):** bmRequestType 0010 0001; wValue high byte = duration in 4 ms steps (0 = until a change); low byte = report ID; wLength 0. Keyboard default: 500 ms; mouse and joystick default: infinite (p.53).
- **GET_PROTOCOL (0x03, boot only, p.54):** returns 0 boot, 1 report.
- **SET_PROTOCOL (0x0B, boot only, p.54):** wValue 0 boot, 1 report. Devices start in report protocol; the host sets what it needs during init.
- **GET_DESCRIPTOR for class descriptors (p.49):** bmRequestType 1000 0001; bRequest 0x06; wValue high byte = class type (0x21 HID, 0x22 Report, 0x23 Physical), low byte = index; wIndex = interface number.

**Subclass and protocol (§4.2-4.3, p.8-9):** bInterfaceSubClass 1 = boot interface. bInterfaceProtocol only matters when subclass = 1: 1 keyboard, 2 mouse.

**Boot keyboard (App. B.1, p.59-60):**
- Input report, 8 bytes: byte 0 modifiers (bits for usages 224-231); byte 1 reserved; bytes 2-7 six keycodes.
- Output (LED) report, 1 byte: bit 0 Num Lock, bit 1 Caps Lock, bit 2 Scroll Lock, bit 3 Compose, bit 4 Kana; bits 5-7 padding. LEDs are absolute, so every output report sets all five (p.60).

**Boot mouse (App. B.2, p.61):** byte 0 bits 0-2 buttons 1-3 (bits 3-7 are padding in the descriptor); byte 1 X, signed 8-bit relative; byte 2 Y, signed 8-bit relative. Extra bytes are optional and the BIOS reads only the first 3 (p.59).

**Boot rules (App. B intro, p.59; App. C p.62):** the BIOS ignores the Report descriptor, so the boot report must match the boot layout exactly, and the reported index for each key must equal its usage ID (p.62).

### 3. Report descriptor format (HID 1.11 §5.2-5.9, §6.2.2, p.14-42)
- **Item prefix (p.14, p.26):** tag bits 7-4, type bits 3-2, size bits 1-0. Size codes: 0 = 0 bytes, 1 = 1, 2 = 2, 3 = 4 bytes.
- **Item types (p.26):** 0 Main, 1 Global, 2 Local, 3 Reserved.
- **Long items (p.27):** prefix 0xFE. No long tags are defined; 0xF0-0xFF are vendor-defined.
- **Main tags (p.28):** Input 1000 00nn, Output 1001 00nn, Feature 1011 00nn, Collection 1010 00nn, End Collection 1100 00nn. 1101-1111 reserved. Main items default to 0 (p.29).
- **Input/Output/Feature bits (p.29-30):** bit 0 Data (0) / Constant (1); bit 1 Array (0) / Variable (1); bit 2 Absolute (0) / Relative (1); bit 3 No Wrap / Wrap; bit 4 Linear / Non Linear; bit 5 Preferred State / No Preferred; bit 6 No Null position / Null state; bit 7 Input reserved (Output and Feature: Non Volatile / Volatile); bit 8 Bit Field / Buffered Bytes; bits 9-31 reserved.
- **Arrays vs variables (p.30):** variable = one field per control. Array = one index per field; out-of-range index = no control asserted. Elements = Logical Max - Logical Min + 1. Report Count = most simultaneous controls.
- **Absolute vs relative (p.30):** mice usually report relative, tablets usually absolute.
- **Logical Min/Max signs (§5.8, p.19):** values are little-endian. If Logical Min and Logical Max are both positive, the field can be read as unsigned. Otherwise, all integers are signed two's complement. Floating point is not allowed.
- **Orientation (§5.9, p.20):** X increases left to right, Y far to near, Z high to low. Binary controls use 0 = off, 1 = on.
- **Null values (§5.10, p.20):** an out-of-range value in a field means "do not change". Including 0 in the null set is recommended.
- **Collections (§6.2.2.6, p.33):** 0x00 Physical, 0x01 Application (mouse, keyboard), 0x02 Logical, 0x03 Report, 0x04 Named Array, 0x05 Usage Switch, 0x06 Usage Modifier; 0x07-0x7F reserved; 0x80-0xFF vendor.
- **Global tags (§6.2.2.7, p.35-36):** Usage Page (0), Logical Min (1), Logical Max (2), Physical Min (3), Physical Max (4), Unit Exponent (5), Unit (6), Report Size (7), Report ID (8), Report Count (9), Push (A), Pop (B). Usage Page extends the usage to 32 bits (p.35).
- **Report IDs (p.36, p.39):** a 1-byte prefix when IDs are used. ID 0 is reserved. Declare the ID before the first Input/Output/Feature item of that report.
- **Local tags (§6.2.2.8, p.39-40):** Usage (0), Usage Min (1), Usage Max (2), Designator Index (3), Designator Min (4), Designator Max (5), String Index (7), String Min (8), String Max (9), Delimiter (A). Local items are unsigned and reset after each Main item. Several Usage tags before one Main item are used in order for its controls.
- **Padding (§6.2.2.9, p.42):** not read.

**What a small safe parser should reject (my suggestions based on the rules above; not spec text):**
- Reserved Main tags, and item type 3.
- Long items (none defined).
- Report ID 0.
- Item data past wDescriptorLength.
- Unbalanced Collection / End Collection.
- Input/Output/Feature with no Report Size or Report Count in effect.
- Total bits per report ID larger than the buffer.
- Array with Logical Max < Logical Min.
- Usage counts that do not match Report Count.
- Signed fields with a range that does not fit the Report Size.

**Absolute tablet:** HID 1.11 has no tablet example. Use Generic Desktop X (0x30) and Y (0x31) as Variable items with the Absolute flag (p.30). Scale them with Logical Min/Max and Physical Min/Max (p.35-36). The usage IDs are in §4.

### 4. Usage pages
**Generic Desktop (0x01), HUT 1.12 Table 6, p.26:** 0x01 Pointer, 0x02 Mouse, 0x06 Keyboard, 0x07 Keypad, 0x08 Multi-axis Controller, 0x09 Tablet PC System Controls. 0x30 X (DV), 0x31 Y (DV), 0x32 Z, 0x38 Wheel (DV), 0x39 Hat switch.

**Button (0x09), HUT 1.12 §12, Table 14, p.67:** 0x00 no button pressed; 0x01 Button 1 (primary/trigger); 0x02 Button 2 (secondary); 0x03 Button 3 (tertiary); 0x04 onward Button 4 to 0xFFFF. Button usages are Selectors, On/Off, Momentary or One-shot depending on the declaration. For arrays, either declare the "no button" usage with Logical Min 0, or set the Null state and use Logical Min 1 (p.67).

**LED (0x08), HUT 1.12 §11, Table 13, p.61:** 0x01 Num Lock, 0x02 Caps Lock, 0x03 Scroll Lock, 0x04 Compose, 0x05 Kana (all On/Off Controls).

**Keyboard/Keypad (0x07), HUT 1.12 §10, Table 12, p.53-59.** Hex IDs. Keys are Selectors (Sel); modifiers 0xE0-0xE7 are Dynamic Flags (DV) (p.53). The Boot column is the minimum a boot keyboard supports (p.53).

| Hex | Name (HUT 1.12) |
|---|---|
| 00 | Reserved (no event indicated) |
| 01 | ErrorRollOver |
| 02 | POSTFail |
| 03 | ErrorUndefined |
| 04-1D | a to z (04 a, 05 b, ... 1D z) |
| 1E-27 | 1 and !, 2 and @, 3 and #, 4 and $, 5 and %, 6 and ^, 7 and &, 8 and *, 9 and (, 0 and ) |
| 28 | Enter (Return) |
| 29 | Escape |
| 2A | Backspace (DELETE) |
| 2B | Tab |
| 2C | Space |
| 2D | - and _ |
| 2E | = and + |
| 2F | [ and { |
| 30 | ] and } |
| 31 | \ and \| |
| 32 | Non-US # and ~ |
| 33 | ; and : |
| 34 | ' and " |
| 35 | Grave Accent and Tilde |
| 36 | , and < |
| 37 | . and > |
| 38 | / and ? |
| 39 | Caps Lock |
| 3A-45 | F1 to F12 (3A F1, 3B F2, 3C F3, 3D F4, 3E F5, 3F F6, 40 F7, 41 F8, 42 F9, 43 F10, 44 F11, 45 F12) |
| 46 | PrintScreen |
| 47 | Scroll Lock |
| 48 | Pause |
| 49 | Insert |
| 4A | Home |
| 4B | PageUp |
| 4C | Delete Forward |
| 4D | End |
| 4E | PageDown |
| 4F | Right Arrow |
| 50 | Left Arrow |
| 51 | Down Arrow |
| 52 | Up Arrow |
| 53 | Keypad Num Lock and Clear |
| 54 | Keypad / |
| 55 | Keypad * |
| 56 | Keypad - |
| 57 | Keypad + |
| 58 | Keypad ENTER |
| 59 | Keypad 1 and End |
| 5A | Keypad 2 and Down Arrow |
| 5B | Keypad 3 and PageDn |
| 5C | Keypad 4 and Left Arrow |
| 5D | Keypad 5 |
| 5E | Keypad 6 and Right Arrow |
| 5F | Keypad 7 and Home |
| 60 | Keypad 8 and Up Arrow |
| 61 | Keypad 9 and PageUp |
| 62 | Keypad 0 and Insert |
| 63 | Keypad . and Delete |
| 64 | Non-US \ and \| |
| 65 | Application |
| 66 | Power |
| 67 | Keypad = |
| 68-73 | F13 to F24 (68 F13 ... 73 F24) |
| 74 | Execute |
| 75 | Help |
| 76 | Menu |
| 77 | Select |
| 78 | Stop |
| 79 | Again |
| 7A | Undo |
| 7B | Cut |
| 7C | Copy |
| 7D | Paste |
| 7E | Find |
| 7F | Mute |
| 80 | Volume Up |
| 81 | Volume Down |
| 82 | Locking Caps Lock |
| 83 | Locking Num Lock |
| 84 | Locking Scroll Lock |
| 85 | Keypad Comma |
| 86 | Keypad Equal Sign |
| 87 | Keyboard International1 |
| 88 | Keyboard International2 |
| 89 | Keyboard International3 |
| 8A | Keyboard International4 |
| 8B | Keyboard International5 |
| 8C | Keyboard International6 |
| 8D | Keyboard International7 |
| 8E | Keyboard International8 |
| 8F | Keyboard International9 |
| 90 | Keyboard LANG1 |
| 91 | Keyboard LANG2 |
| 92 | Keyboard LANG3 |
| 93 | Keyboard LANG4 |
| 94 | Keyboard LANG5 |
| 95 | Keyboard LANG6 |
| 96 | Keyboard LANG7 |
| 97 | Keyboard LANG8 |
| 98 | Keyboard LANG9 |
| 99 | Keyboard Alternate Erase |
| 9A | Keyboard SysReq/Attention |
| 9B | Keyboard Cancel |
| 9C | Keyboard Clear |
| 9D | Keyboard Prior |
| 9E | Keyboard Return |
| 9F | Keyboard Separator |
| A0 | Keyboard Out |
| A1 | Keyboard Oper |
| A2 | Keyboard Clear/Again |
| A3 | Keyboard CrSel/Props |
| A4 | Keyboard ExSel |
| A5-AF | Reserved |
| B0 | Keypad 00 |
| B1 | Keypad 000 |
| B2 | Thousands Separator |
| B3 | Decimal Separator |
| B4 | Currency Unit |
| B5 | Currency Sub-unit |
| B6 | Keypad ( |
| B7 | Keypad ) |
| B8 | Keypad { |
| B9 | Keypad } |
| BA | Keypad Tab |
| BB | Keypad Backspace |
| BC-BD | Keypad A, Keypad B |
| BE-BF | Keypad C, Keypad D |
| C0-C1 | Keypad E, Keypad F |
| C2 | Keypad XOR |
| C3 | Keypad ^ |
| C4 | Keypad % |
| C5 | Keypad < |
| C6 | Keypad > |
| C7 | Keypad & |
| C8 | Keypad && |
| C9 | Keypad \| |
| CA | Keypad \|\| |
| CB | Keypad : |
| CC | Keypad # |
| CD | Keypad Space |
| CE | Keypad @ |
| CF | Keypad ! |
| D0-D7 | Keypad Memory Store, Recall, Clear, Add, Subtract, Multiply, Divide, +/- (D0 Store, D1 Recall, D2 Clear, D3 Add, D4 Subtract, D5 Multiply, D6 Divide, D7 +/-) |
| D8-DD | Keypad Clear, Clear Entry, Binary, Octal, Decimal, Hexadecimal |
| DE-DF | Reserved |
| E0 | Keyboard Left Control |
| E1 | Keyboard Left Shift |
| E2 | Keyboard Left Alt |
| E3 | Keyboard Left GUI |
| E4 | Keyboard Right Control |
| E5 | Keyboard Right Shift |
| E6 | Keyboard Right Alt |
| E7 | Keyboard Right GUI |

Rows 0x87-0xB6 were read in HUT 1.12 p.57-58 and the rest of the 0xB7-0xDD block was read on p.58-59. The names above are from those pages.

**Newer HUT check (HUT 1.13 and 1.22):**
- **HUT 1.13** (cover: 05/29/2020, Version 1.13). Its keyboard pages (p.53-59) match 1.12 on every row I compared, but its footers still say "Version 1.12". I compared visually, row by row.
- **HUT 1.22** (cover: Version 1.22, 1996-2021; revision history: 1.22 dated April 5, 2021). This is the newest version I found on usb.org. Its keyboard page (printed p.82-88) matches the 1.12 usage IDs and names I could read. Differences found:
  - 0x00 is printed as "Reserved" (1.12: "Reserved (no event indicated)").
  - Footnote numbering changed.
  - The column headers are "Unix" and "Usage Type" (1.12: "UNIX" with no type column).
  - Some Usage type entries are now listed as Sel for every key.
- No usage ID from 0x04 to 0xE7 changed in the rows I could read. Glyph detail for the bracket and quote keys (0x2F, 0x30, 0x34) is too small to confirm from the page image. Verify those three names against the PDF at full size if they matter to C2O.
- 1.22 Button page (0x09) and the Ordinal page: not compared.

**Capture decode (your capture, checked against the layouts above):**
- Keyboard device descriptor (18 bytes): bLength 0x12, type 0x01, bcdUSB 0x0200, class/subclass/protocol 0, bMaxPacketSize0 0x40, idVendor 0x0627, idProduct 0x0001, bcdDevice 0x0000, iManufacturer 1, iProduct 4, iSerialNumber 0x0B, bNumConfigurations 1. Matches the MS field list and offsets. bMaxPacketSize0 of 64 is correct for full or high speed (MS page).
- Keyboard configuration (34 bytes): config header 09 02 22 00 01 01 08 A0 32 (wTotalLength 0x22 = 34, one interface, configuration value 1, bmAttributes 0xA0 = bus-powered with remote wake-up, bMaxPower 0x32 = 100 mA in 2 mA units). The HID App. E.2 sample has the same bmAttributes pattern and the same 2 mA unit (p.67). Interface 09 04 00 00 01 03 01 01 00: class 3 (HID), subclass 1 (boot), protocol 1 (keyboard). HID 09 21 11 01 00 01 22 3F 00: bcdHID 0x0111 (1.11), one Report descriptor of length 0x3F = 63. Endpoint 07 05 81 03 08 00 07: IN endpoint 1, interrupt, 8 bytes, interval 7 (ms, per App. E.5).
- **Cross-check of the keyboard report descriptor length:** I rebuilt the App. E.6 keyboard report descriptor from the spec listing and counted 63 bytes, which matches wDescriptorLength 0x3F. That shows the capture's length field is consistent with a standard boot keyboard report descriptor. I did not see your actual report descriptor bytes, so I could not compare them byte by byte.
- Tablet configuration (34 bytes): 09 02 22 00 01 01 07 A0 32 (wTotalLength 34, iConfiguration 7). Interface 09 04 00 00 01 03 00 00 00: class 3, subclass 0 (no boot), protocol 0. Matches the non-boot absolute tablet you described. HID 09 21 01 00 00 01 22 4A 00: bcdHID 0x0101, Report descriptor length 0x4A = 74. Endpoint 07 05 81 03 08 00 04: IN endpoint 1, interrupt, 8 bytes, interval 4 ms.

**Mismatch to check:**
- The tablet's bcdHID is 0x0101 (HID 1.01), while the keyboard's is 0x0111 (HID 1.11). Both are valid numbers, but they differ. If the tablet should claim HID 1.11, change it. The report descriptor length (74) and contents cannot be checked from these bytes.
- The MS configuration page says MaxPower is in mA units, but its sample (0xFA = 500 mA) and the HID sample (0x32 = 100 mA) both use 2 mA units. Use 2 mA units.

### 5. Hubs
- Not read. Neither the HID documents nor the MS pages I opened cover hub class requests, hub descriptors or port status requests. The MS case study shows that hub drivers report enumeration failures, which is a hint, not a spec.

### 6. Key repeat, LEDs, phantom and rollover (HID App. C, p.62; §7.2.4, p.52-53)
- Key repeat is host-side. "Repeat Rate" and "Delay Before First Repeat" come from the host or from the Idle request (p.62).
- The keyboard must support SET_IDLE and must report at the idle rate or on GET_REPORT, even with no new keys (p.62). Default: 500 ms (p.53).
- LEDs: the host sends them with SET_REPORT (Output). LEDs are absolute, so each report sets all of them (p.60, p.62).
- Phantom/rollover: when more keys are down than the Report Count (6 for the boot keyboard), every array field carries ErrorRollOver (0x01). An invalid key combination may also report a phantom state (p.62).
- Key order in array fields has no meaning; the host works out changes by comparing with the previous report (p.62).

### 7. Licence terms (paraphrased)
- **HUT 1.22 (copyright page, p.4 printed, PDF p.5):** the spec is "as is," with no warranty. The USB-IF grants a copyright licence to reproduce it for internal use, and a licence to use it as reasonably necessary to implement it (for example, in a product). No other licence is granted, including any patent or other IP right. Authors disclaim infringement liability. Patents are therefore not licensed by this text, and C2O needs a patent check before shipping.
- **HUT 1.13 and HID 1.11 (p.vii):** the HID 1.11 page grants reproduction for internal use only, with no other licence, and disclaims infringement. The HID 1.11 page does not contain the implementation-use grant that HUT 1.22 has. Treat the HID 1.11 wording as narrower.
- **USB 2.0 download page (read):** "as is," no warranty; the user takes the full risk. The ZIP includes the USB 2.0 Adopters Agreement and others. Not opened.

## Current best practices
- Build the HID path from the tables above. Keep the boot keyboard and boot mouse on the boot layouts.
- Set the protocol with SET_PROTOCOL at init (p.54).
- Use the 8-byte boot keyboard report as the minimum; use the report descriptor for extra keys and LEDs.
- Absolute tablet: X and Y as Absolute Variable items (p.30), full report on each change.
- For enumeration: 8-byte first read, then the full descriptor, then the config descriptor in two steps (MS pages).

## Breaking changes / gotchas
- Size code 3 means 4 bytes (p.26).
- Report ID 0 is reserved (p.36).
- Boot mouse X and Y are signed 8-bit relative (-127 to 127), so an absolute tablet does not fit the boot protocol.
- MaxPower units: 2 mA (HID App. E.2; MS sample). The MS text says mA, which contradicts its own sample.
- Keyboard usage labels: HUT 1.22 renames 0x00. Check names against the version you cite.

## Unverified (still open)
- **USB 2.0 Chapter 9 text:** the standard request numbers other than GET_DESCRIPTOR (0x06) and SET_DESCRIPTOR (0x07), exact SET_ADDRESS and SET_CONFIGURATION rules, device-level timing (port reset length, the wait after reset, the wait after SET_ADDRESS). Not read, because the ZIP was not fetched.
- **MS-XUSBI timing (250 ms after D+/D- pull-up):** seen in a search snippet only. MS-XUSBI was not opened, and it is device-side, not host timing.
- **Endpoint and interface MS pages:** the dedicated pages returned 404. Their field lists come from the configuration page instead.
- **MS string-descriptor byte layout:** the page gives the request rules but not the byte-by-byte layout.
- **Hub class and port requests:** not read.
- **HUT 1.22 Button page and Ordinal page:** not compared. The Button page was read in 1.12 only.
- **HUT 1.22 bracket and quote glyphs (0x2F, 0x30, 0x34):** too small to confirm from the image.
- **HID 1.11 §6.2.2.9 (padding), §6.2.3 (physical descriptors), §5.7 (strings), §8 (report protocol, p.55-57), App. D:** not read.
- **Tablet report descriptor (74 bytes):** not available to me, so its contents are unverified.
- **Licence beyond the copyright pages:** the USB-IF adopters agreements and any patent position are not verified.
- **QEMU QMP MouseInfo absolute flag and 0-0x7fff range:** the QMP page was opened, but the MouseInfo section was not found in the parts read.
- **UTM controller choice:** UTM does not say which USB controller (xHCI or EHCI) it uses by default for input, or how many ports.

## Sources
- https://www.usb.org/sites/default/files/documents/hid1_11.pdf: Device Class Definition for HID 1.11 (6/27/01). Read as images: printed p.vii, 8, 9, 14-15, 19-20, 22-23, 26-30, 33, 35-36, 39-40, 49-54, 59-62, 66-69.
- https://www.usb.org/sites/default/files/documents/hut1_12v2.pdf: HID Usage Tables 1.12 (10/28/2004). Read: printed p.26, 53-62, 66, 67.
- https://www.usb.org/sites/default/files/hut1_13.pdf: HID Usage Tables 1.13 (05/29/2020). Read: cover and printed p.53-59.
- https://www.usb.org/sites/default/files/hut1_22.pdf: HID Usage Tables 1.22 (April 5, 2021 revision). Read: cover, revision history (PDF p.4), copyright (PDF p.5), printed p.82-88.
- https://www.usb.org/document-library/usb-20-specification: USB 2.0 download page (06/03/2025). Read the page only; the ZIP was not fetched.
- https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-control-transfer: How to Send a USB Control Transfer (updated 2025-04-09). Read.
- https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-device-descriptors: USB Device Descriptors (updated 2025-07-18). Read.
- https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-configuration-descriptors: USB Configuration Descriptors (updated 2025-07-18). Read (also covers interface and endpoint fields).
- https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-string-descriptors: USB String Descriptors (updated 2025-07-18). Read.
- https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/case-study--troubleshooting-an-unknown-usb-device-by-using-etw-and-netmon: Case Study, Unknown USB Device (updated 2025-05-30). Read.
- https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/usb-interface-descriptors and .../usb-endpoint-descriptors: returned 404. Not read.
- https://learn.microsoft.com/en-us/windows-hardware/drivers/hid/hid-usages, .../top-level-collections-opened-by-windows-for-system-use, .../interpreting-hid-reports: HID Windows pages from the first pass (2025-07-18, 2025-07-18, 2026-04-15). Read earlier.
- https://www.qemu.org/docs/master/system/devices/usb.html: QEMU USB emulation (master, 11.2.50). Read earlier.
- https://www.qemu.org/docs/master/interop/qemu-qmp-ref.html: QEMU QMP reference. Opened; MouseInfo not found in the parts read.
- https://docs.getutm.app/settings-qemu/input/ and https://docs.getutm.app/guest-support/sharing/usb/: UTM pages (no dates). Read earlier.
