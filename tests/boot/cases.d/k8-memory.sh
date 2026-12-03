# K8 (a Request from harden): /reserved-memory without the empty "ranges"
# the devicetree spec requires. fdt_reg can't translate its children, so
# memory.c reserves them untranslated, and refuses to boot for a no-map
# region it can't place for sure. The device trees are QEMU's own with one
# node added, made here with dtc (the cases are skipped without it).
if command -v dtc >/dev/null 2>&1; then
  dts="$OUT/k8-virt.dts"
  qemu-system-aarch64 -machine virt,gic-version=3,dumpdtb="$OUT/k8-virt.dtb" -cpu cortex-a76 -smp 1 -m 512M -nic none \
    -nographic -monitor none >"$OUT/k8-dumpdtb.log" 2>&1 || sed 's/^/     | dumpdtb: /' "$OUT/k8-dumpdtb.log"
  dtc -q -I dtb -O dts "$OUT/k8-virt.dtb" -o "$dts" || echo "     | dtc could not read QEMU's device tree"
  for kind in plain nomap; do
    extra=""; [ $kind = nomap ] && extra="no-map;"
    # Insert the node before the root's closing brace: the last "};" line
    # (dtc versions differ in what follows it, e.g. a blank line).
    last=$(grep -n '^};' "$dts" | tail -1 | cut -d: -f1)
    head -n $((last - 1)) "$dts" > "$OUT/k8-$kind.dts"
    printf '\treserved-memory {\n\t\t#address-cells = <0x02>;\n\t\t#size-cells = <0x02>;\n\t\tresv@50000000 {\n\t\t\treg = <0x00 0x50000000 0x00 0x100000>;\n\t\t\t%s\n\t\t};\n\t};\n};\n' "$extra" >> "$OUT/k8-$kind.dts"
    dtc -q -I dts -O dtb "$OUT/k8-$kind.dts" -o "$OUT/k8-$kind.dtb" || echo "     | dtc failed on k8-$kind.dts"
  done
fi
if [ ! -f "$OUT/k8-plain.dtb" ] || [ ! -f "$OUT/k8-nomap.dtb" ]; then
  if command -v dtc >/dev/null 2>&1; then
    echo "skip k8-resv-noranges, k8-resv-noranges-nomap: the device trees could not be made (see above)"
  else
    echo "skip k8-resv-noranges, k8-resv-noranges-nomap: no dtc"
  fi
else
  DTB="$OUT/k8-plain.dtb"
  run_case k8-resv-noranges "virt,gic-version=3" 1 \
    "c2o: memory: reserved-memory/resv@50000000: no ranges, reserved untranslated" \
    "c2o: pmm ok" \
    "c2o: powering off"
  DTB="$OUT/k8-nomap.dtb"
  EXPECT_FAULT=1
  run_case k8-resv-noranges-nomap "virt,gic-version=3" 1 \
    "c2o: memory: reserved-memory/resv@50000000 is no-map but can't be translated (no ranges): refusing to boot" \
    "PANIC"
  EXPECT_FAULT=0
  DTB=""
fi
