#!/usr/bin/env python3
"""Turn llvm-readobj's view of a PE file into plain fact lines.

tests/host/test_pe.c prints the same facts from our parser and compares
the two sets: llvm-readobj is an independent PE reader, so agreement means
our parser reads the file the way LLVM does. Our own code.

Usage: readobj_facts.py FILE > FILE.facts   (LLVM_READOBJ names the tool)

Facts (one per line, hex in lower case, sorted):
  header machine=0xaa64 chars=0x22 base=0x140000000 entry=0x10b8 image=0x7000
         headers=0x400 salign=0x1000 falign=0x200 subsystem=3 dllchars=0x8160
         stack=0x100000/0x1000 heap=0x100000/0x1000
  section NAME rva=0x1000 vsize=0x15c raw=0x15c at=0x400 flags=0x60000020
                                    (raw = min(raw size, vsize); at = file offset, 0 if raw is 0)
  dir IDX rva=0x2094 size=0x3c                                     (only directories with a size)
  importdll DLL ilt=0x20d0 iat=0x20f8
  import DLL SYMBOL hint=N   |  import DLL #ORDINAL
  delaydll DLL handle=0x3000 iat=0x3008 int=0x2068
  delay DLL SYMBOL hint=N    |  delay DLL #ORDINAL
  export ORDINAL NAME rva=0x1000 | export ORDINAL NAME fwd=DLL.NAME (NAME "-" if none)
  reloc 0x2000                                                     (DIR64 relocations only)
  tls start=0x5000 end=0x5008 index=0x301c callbacks=0x4008 zerofill=0x0  (RVAs)
  function 0x1018 len=132 packed|fragment|xdata=0x2158           (.pdata entries)
"""
import os
import re
import subprocess
import sys

DIR_NAMES = ["ExportTable", "ImportTable", "ResourceTable", "ExceptionTable", "CertificateTable",
             "BaseRelocationTable", "Debug", "Architecture", "GlobalPtr", "TLSTable", "LoadConfigTable",
             "BoundImport", "IAT", "DelayImportDescriptor", "CLRRuntimeHeader", "Reserved"]


def num(s):
    return int(s, 16) if s.lower().startswith("0x") else int(s)


def field(text, name):
    m = re.search(r"^\s*" + re.escape(name) + r":\s*(\S+)", text, re.M)
    if not m:
        sys.exit(f"readobj_facts: no {name}")
    return num(m.group(1))


def flags_after(text, label):
    m = re.search(re.escape(label) + r"\s*\[\s*\((0x[0-9A-Fa-f]+)\)", text)
    return num(m.group(1)) if m else 0


def blocks(text, opener):
    """Brace blocks whose line starts with `opener {` (nested ones too)."""
    out, i = [], 0
    pat = re.compile(r"^[ \t]*" + re.escape(opener) + r" \{", re.M)
    while True:
        m = pat.search(text, i)
        if not m:
            return out
        i = m.start()
        depth, j = 0, i
        while True:
            c = text[j]
            if c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    break
            j += 1
        out.append(text[i:j + 1])
        i = j + 1


def main():
    path = sys.argv[1]
    readobj = os.environ.get("LLVM_READOBJ", "llvm-readobj")
    text = subprocess.run([readobj, "--file-headers", "--sections", "--coff-imports",
                           "--coff-exports", "--coff-basereloc", "--coff-tls-directory", "--unwind",
                           path], check=True, capture_output=True, text=True).stdout
    facts = []
    base = field(text, "ImageBase")
    coff = blocks(text, "ImageFileHeader")[0]
    opt = blocks(text, "ImageOptionalHeader")[0]
    machine = int(re.search(r"Machine: .*\((0x[0-9A-Fa-f]+)\)", coff).group(1), 16)
    chars = flags_after(coff, "Characteristics")
    dllchars = flags_after(opt, "Characteristics")
    facts.append(
        f"header machine={machine:#x} chars={chars:#x} base={base:#x} entry={field(opt, 'AddressOfEntryPoint'):#x} "
        f"image={field(opt, 'SizeOfImage'):#x} headers={field(opt, 'SizeOfHeaders'):#x} "
        f"salign={field(opt, 'SectionAlignment'):#x} falign={field(opt, 'FileAlignment'):#x} "
        f"subsystem={int(re.search(r'Subsystem: .*\((0x[0-9A-Fa-f]+)\)', opt).group(1), 16)} dllchars={dllchars:#x} "
        f"stack={field(opt, 'SizeOfStackReserve'):#x}/{field(opt, 'SizeOfStackCommit'):#x} "
        f"heap={field(opt, 'SizeOfHeapReserve'):#x}/{field(opt, 'SizeOfHeapCommit'):#x}")
    for idx, name in enumerate(DIR_NAMES):
        rva, size = field(opt, name + "RVA"), field(opt, name + "Size")
        if size:
            facts.append(f"dir {idx} rva={rva:#x} size={size:#x}")
    for sec in blocks(text, "Section"):
        name = re.search(r"Name: (\S*) \(", sec).group(1)
        vsize, rawsize = field(sec, "VirtualSize"), field(sec, "RawDataSize")
        if not vsize:
            vsize = rawsize
        flags = flags_after(sec, "Characteristics")
        raw = min(rawsize, vsize)
        at = field(sec, "PointerToRawData") if raw else 0
        facts.append(f"section {name} rva={field(sec, 'VirtualAddress'):#x} vsize={vsize:#x} "
                     f"raw={raw:#x} at={at:#x} flags={flags:#x}")
    for kind, opener in (("import", "Import"), ("delay", "DelayImport")):
        for imp in blocks(text, opener):
            if not re.search(r"^\s*Name: ", imp, re.M):
                continue   # DelayImport's nested per-symbol blocks have no Name
            dll = re.search(r"^\s*Name: (\S+)", imp, re.M).group(1)
            if kind == "import":
                facts.append(f"importdll {dll} ilt={field(imp, 'ImportLookupTableRVA'):#x} "
                             f"iat={field(imp, 'ImportAddressTableRVA'):#x}")
            else:
                facts.append(f"delaydll {dll} handle={field(imp, 'ModuleHandle'):#x} "
                             f"iat={field(imp, 'ImportAddressTable'):#x} int={field(imp, 'ImportNameTable'):#x}")
            for m in re.finditer(r"Symbol: (\S*) \((\d+)\)", imp):
                # readobj prints the hint for a named import, the ordinal otherwise
                sym = f"{m.group(1)} hint={m.group(2)}" if m.group(1) else f"#{m.group(2)}"
                facts.append(f"{kind} {dll} {sym}")
    for ex in blocks(text, "Export"):
        ordinal = field(ex, "Ordinal")
        m = re.search(r"^\s*Name: ?(\S*)$", ex, re.M)
        name = m.group(1) if m and m.group(1) else "-"
        fwd = re.search(r"ForwardedTo: (\S+)", ex)
        if fwd:
            facts.append(f"export {ordinal} {name} fwd={fwd.group(1)}")
        else:
            rva = field(ex, "RVA")
            if rva:
                facts.append(f"export {ordinal} {name} rva={rva:#x}")
    for ent in blocks(text, "Entry"):
        if re.search(r"Type: DIR64", ent):
            facts.append(f"reloc {field(ent, 'Address'):#x}")
    tls = [t for t in blocks(text, "TLSDirectory") if "AddressOfCallBacks" in t]
    if tls:
        t = tls[0]
        cb = field(t, "AddressOfCallBacks")
        facts.append(f"tls start={field(t, 'StartAddressOfRawData') - base:#x} "
                     f"end={field(t, 'EndAddressOfRawData') - base:#x} index={field(t, 'AddressOfIndex') - base:#x} "
                     f"callbacks={(cb - base) if cb else 0:#x} zerofill={field(t, 'SizeOfZeroFill'):#x}")
    for fn in blocks(text, "RuntimeFunction"):
        if "ExceptionRecord:" in fn:
            kind = f"xdata={field(fn, 'ExceptionRecord') - base:#x}"
        else:
            kind = "fragment" if re.search(r"Fragment: Yes", fn) else "packed"
        facts.append(f"function {field(fn, 'Function') - base:#x} len={field(fn, 'FunctionLength')} {kind}")
    print("\n".join(sorted(facts)))


if __name__ == "__main__":
    main()
