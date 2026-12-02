/* W1: built twice with bases the kernel can't use as they are (ntdll's own
 * base, and 0, below the lowest user address), so ntdll or the program must
 * move: every relocated pointer must still point at its target. LINK_BASE
 * is the base it was linked at. Our own code. */
#include "w1lib.h"

static int targets[4] = { 10, 20, 30, 40 };
static int *const table[4] = { &targets[0], &targets[1], &targets[2], &targets[3] };
static const char *const words[2] = { "moved", "kept" };

/* The ImageBase field of the image whose headers are at base (since W2 the
 * kernel writes the real base there when it moves an image). */
static uint64_t header_base(uint64_t base) {
    const uint8_t *h = (const uint8_t *)(uintptr_t)base;
    uint32_t lfanew = (uint32_t)h[0x3c] | (uint32_t)h[0x3d] << 8;
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = v << 8 | h[lfanew + 4 + 20 + 24 + i];
    return v;
}

int main(void) {
    for (int i = 0; i < 4; i++)
        if (table[i] != &targets[i] || *table[i] != 10 * (i + 1)) { w1_print("win: reloc FAIL\n"); return 1; }
    uint64_t base = w1_peb()->image_base_address;
    /* Where ntdll went: an imported function's address (from the IAT). */
    uint64_t nt = (uint64_t)(uintptr_t)NtWriteFile;
    int nt_kept = nt >= 0x180000000ull && nt < 0x180000000ull + 0x100000;
    if (header_base(base) != base) { w1_print("win: reloc FAIL: the header's ImageBase\n"); return 1; }
    /* ntdll's headers: its first page, found from the address going down. */
    uint64_t nb = nt & ~0xffffull;
    while (((const uint8_t *)(uintptr_t)nb)[0] != 'M' || ((const uint8_t *)(uintptr_t)nb)[1] != 'Z') nb -= 0x10000;
    if (header_base(nb) != nb) { w1_print("win: reloc FAIL: ntdll's ImageBase\n"); return 1; }
    w1_print("win: reloc ok, base ");
    w1_print(words[base == LINK_BASE]);
    w1_print(", ntdll ");
    w1_print(words[nt_kept]);
    w1_print("\n");
    return 0;
}
