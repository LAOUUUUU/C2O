#!/usr/bin/env python3
"""Check build/c2o.img against the arm64 Image header layout
(docs.kernel.org/arch/arm64/booting.html). Our own script."""
import struct, sys

img_path, elf_path = sys.argv[1], sys.argv[2]
img = open(img_path, "rb").read()
errors = []
if len(img) < 64:
    sys.exit("image shorter than its 64-byte header")
code0, code1, text_offset, image_size, flags = struct.unpack_from("<IIQQQ", img, 0)
magic = img[56:60]
if magic != b"ARM\x64":
    errors.append(f"magic at 56 is {magic!r}, want b'ARM\\x64'")
if code0 >> 26 != 0b000101:
    errors.append(f"code0 {code0:#x} is not a branch")
if text_offset != 0x200000:
    errors.append(f"text_offset {text_offset:#x}, want 0x200000")
if image_size < len(img):
    errors.append(f"image_size {image_size} smaller than the file ({len(img)})")
if flags != 0x2:
    errors.append(f"flags {flags:#x}, want 0x2 (little-endian, 4K pages, 2 MB-aligned base)")

# The ELF's entry must be the linked start (0x40000000 + text_offset).
elf = open(elf_path, "rb").read()
entry = struct.unpack_from("<Q", elf, 24)[0]
KERNEL_VBASE = 0xffff000000000000
if entry != KERNEL_VBASE + 0x40000000 + text_offset:
    errors.append(f"ELF entry {entry:#x}, want {KERNEL_VBASE + 0x40000000 + text_offset:#x}")

# image_size must cover the whole kernel, .bss and boot stack included.
import subprocess
syms = {}
for line in subprocess.run(["llvm-nm", elf_path], capture_output=True, text=True, check=True).stdout.splitlines():
    parts = line.split()
    if len(parts) == 3:
        syms[parts[2]] = int(parts[0], 16)
want = syms.get("__kernel_end", 0) - syms.get("__kernel_start", 0)
if image_size != want:
    errors.append(f"image_size {image_size} != __kernel_end - __kernel_start ({want})")

for e in errors:
    print("check_image:", e)
if errors:
    sys.exit(1)
print(f"check_image: ok ({len(img)} bytes, image_size {image_size})")
