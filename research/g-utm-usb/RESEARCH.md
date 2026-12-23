# Research: G-utm part 2, USB input (xHCI + HID), and whether to build it now
**Date:** 2026-12-23
**Status:** PARKED by Lao 2026-12-23 (option A). No code written
**Researcher:** Claude Code (spec reading by Haiku agents, checked against our own captures)

## Question
UTM's window sends the keyboard and pointer over USB, and C2O has no USB
driver. What would a USB driver take, may we write it, and is it the best
way to get typing in UTM now?

## Short answer
- **Typing and the pointer in UTM work today without USB**, by giving the VM
  virtio input devices. No kernel change. Tested below.
- **A USB driver is still needed later**: for VMs we don't set up ourselves,
  and for real computers. It is a large piece of work (7 milestones).
- **The xHCI licence isn't clean.** The specification grants no patent
  licence; the only one offered is a contract to sign.
- **Recommendation: option A** (virtio input now, USB parked with this plan
  ready).

## Findings

### Virtio input in UTM (our own test, UTM 5.0.9, 2026-12-23)
A VM with USB switched off (`Input` / `UsbBusSupport` = `Disabled`) and the
additional arguments `-device virtio-keyboard-pci -device virtio-tablet-pci`:
- C2O found both devices (`/dev/input/0` and `1`), with the drivers it
  already has (G3, over PCI since P3).
- Text sent through UTM's own keyboard input was typed into the shell, with
  capitals and Enter, and commands ran.
- In `/bin/paint`, clicks at (200,200), (640,400) and (1000,600) painted at
  those places. Esc ended it and the console came back.
- **Limits:** the VM must be set up this way (a `.utm` file we hand out can
  be). Sharing the Mac's USB devices with the VM is off. The input came
  from UTM's scripting; a person typing in the window is still to be tried.

### UTM's USB devices (our own measurement)
UTM's arguments, run with this Mac's QEMU 11.1.3; UTM's own QEMU is 10.0.12,
so the registers must be read again there.
- **Controllers:** `nec-usb-xhci` (1033:0194) with the three input devices,
  and `qemu-xhci` (1b36:000d) for shared Mac USB devices. Each has: version
  1.0, 64 slots, 16 interrupters, 8 ports (4 USB 3, then 4 USB 2), 64-bit
  addresses, 32-byte contexts, no scratchpad buffers, one event ring segment,
  and an MSI-X table of 16 inside BAR0.
- **Devices:** all at 480 Mb/s straight on the ports, so no hub driver:

| Device | Interface (class/subclass/protocol) | Report descriptor | Endpoint 0x81 |
|---|---|---|---|
| Keyboard | 3/1/1 (boot keyboard) | 63 bytes | 8 bytes, interval 7 |
| Mouse | 3/1/2 (boot mouse) | 52 bytes | 4 bytes, interval 7 |
| Tablet | 3/0/0 (**no boot protocol**) | 74 bytes | 8 bytes, interval 4 |

- Traffic seen: Shift+B is `02 00 05 00...`, Caps Lock `00 00 39...`, and the
  LED is set with SET_REPORT `21 09 00 02 00 00 01 00`, data `02`.
- The tablet is the pointer worth having (absolute, no grabbing), and only
  its report descriptor says what its bytes mean. So a parser is needed.

### May we write an xHCI driver?
Read by us: page 2 of the specification (revision 2.0, October 2025) and
Intel's xHCI Adopters Agreement (form dated 12.08.08, the copy on intel.es;
the current form on intel.com couldn't be opened).
- **The specification** grants no licence of any kind and points to Intel for
  one. It is public to read; our code would be our own, from the spec's
  facts.
- **The agreement** covers "Compliant Portions" of hardware or software
  (1.6), so drivers are in scope. Its patent licence is royalty-free, but
  only for those who sign, before their first sale (1.4, 3.1a). The signer
  must license its own necessary patents back (3.1b). It runs for 5 years,
  with granted licences surviving (5.1, 5.4).
- **Not answered by the text:** whether someone who never sells anything
  needs it, whether a private person can sign (it asks for a company), and
  which patents exist or when they end.
- **How this compares with exFAT** (parked): there, no route covered us.
  Here a free route exists on paper, and nothing says how a non-seller
  stands. This is a reading of the text, not legal advice.
- USB itself and HID: see the external notes for what usb.org's pages say.

### Where C2O stands
- Ready: PCI, BAR mapping, MSI-X, DMA memory, threads and wait queues, one
  input layer (`input_report`) with key codes, LEDs, the console keymap and
  `/dev/input/N`.
- Missing for USB:
  - the input layer only takes devices at boot, and can't remove one;
  - `/dev/input` is filled once;
  - USB keyboards don't repeat held keys, so C2O must (virtio's came from
    QEMU);
  - a map from HID key numbers to C2O's key codes.

## Options
| | What | Cost | For | Against |
|---|---|---|---|---|
| **A (recommended)** | Virtio input in our UTM setup; USB parked with this plan | done, plus docs and a tester `.utm` | works now, no licence question | only in VMs set up our way |
| **B** | Build xHCI + HID now | large, 7 milestones | any UTM VM; a step to real computers | licence question open; delays the desktop (G7-G9) |
| **C** | Ask Intel about the agreement first, build after | a letter from Lao, then B | clean footing | slow, and it asks for a company |

A and C fit together: use A now, and ask before USB is needed. USB becomes
necessary for real computers (Apple Silicon and PCs, phase 9), USB network
adapters (N9), and VMs we don't configure.

## Plan, if and when USB is built
Decision 029 and lock rank 46 (the controller's lock: between virtio 45 and
the input queue 47) are to be confirmed on the status board.

```
usb_desc.c      pure: descriptors, checked field by field
hid_report.c    pure: report descriptor -> fields; report -> values
hid_keys.c      pure: HID keys to C2O key codes, rollover, repeat timing
xhci_ring.c     pure: rings, cycle bits, contexts for both sizes
xhci.cpp        the controller: reset, rings, MSI-X, ports, commands
usb_core.cpp    one thread: finds, addresses and sets up devices
usb_hid.cpp     keyboards, mice and tablets into input_report
```
- One interrupter and one MSI-X vector (INTx fallback, as in P4).
- One USB thread does everything that waits (resets, control transfers);
  the interrupt handler only takes finished transfers.
- The first scan finishes before `/dev/input` is filled, with a time limit,
  so a bad device can't stop the boot. Hot-plug comes later.
- Anything that isn't a keyboard, mouse or tablet is left alone and logged.
  UTM's second controller can carry any device from the Mac.
- A device is never trusted: lengths, counts and numbers it sends are checked
  before use.

| # | What | Tests | Size |
|---|---|---|---|
| **U0** | The pure parts | host: the captured descriptors and reports, every truncation, 300,000 mutated ones; rings against a model controller | M |
| **U1** | Controller start: reset, rings, a no-op command, MSI-X | boot: `usb-noop` on both controllers, INTx fallback, no controller | M |
| **U2** | Ports, addressing, descriptors | boot: `usb-list` with all three devices, on USB 2 and 3 ports, an unknown device left alone | M-L |
| **U3** | Keyboard: typing, repeat, LEDs | boot: QMP keys as in `input-keys` | M |
| **U4** | Mouse and tablet through the report parser | boot: QMP pointer as in `input-tablet` | M |
| **U5** | Plugging and unplugging while running | boot: `device_add` / `device_del` under load | M-L |
| **U6** | HVF, and UTM's default USB setup | by hand | S |

Hubs, isochronous transfers, storage and USB networking are left out.

## Test plan sketch
First failing tests, in `test_usb_desc.c` and `test_hid_report.c`:
- [ ] The captured keyboard configuration gives one boot keyboard with
  endpoint 0x81, 8 bytes, interval 7; cut at every length it is refused.
- [ ] A descriptor of length 0 ends the walk instead of looping.
- [ ] The tablet's report descriptor gives absolute X and Y, buttons and a
  wheel; the same bytes with a huge report size or count are refused.
- [ ] Two keys down, one up: only that key is released. A rollover report
  changes nothing.
- [ ] A ring wraps through its link entry with the cycle bit right.

## Still to read before U1-U2
In the xHCI specification: the step-by-step text for Enable Slot, Address
Device, Configure Endpoint and Stop Endpoint (4.6.3-4.6.9; their layouts are
read), controller error recovery (4.24.1), and any rule on memory order
before a doorbell (none found yet). See the notes' open points.

## Risks and unknowns
- The licence question above.
- Both kinds of device in one VM: which one QEMU feeds wasn't tried.
- The notes give the endpoint interval in ms; at 480 Mb/s it is a power of
  two of 125 µs steps. Check it in the specification before U2.
- QEMU is forgiving; a real controller needs waits and recovery that QEMU
  won't show missing.
- HID report parsing is a classic place for memory bugs. It gets the same
  fuzzing as the ELF, PE and GPT readers.

## Decision
**Lao picked A on 2026-12-23: USB is parked.** Before un-parking, settle the
licence question (option C). As planned then: with A, the next piece of work would be the tester preview's
`.utm` file, or the desktop track (G7 text engine).

## Sources
| Source | Where | What we learned |
|---|---|---|
| Our own runs | UTM 5.0.9; QEMU 11.1.3 with UTM's arguments and packet capture | everything under the two measurement headings |
| xHCI specification 2.0, Intel 868296 | [notes and URLs](EXTERNAL-xhci.md) | registers, rings, licence page |
| xHCI Adopters Agreement | https://www.intel.es/content/dam/www/public/us/en/documents/technical-specifications/xhci-adopters-agreement.pdf | patent terms |
| USB and HID documents | [notes and URLs](EXTERNAL-usb-hid.md) | descriptors, reports, key numbers |
