/* W1: built twice with bases the kernel can't use as they are (ntdll's own
 * base, and 0, below the lowest user address), so ntdll or the program must
 * move: every relocated pointer must still point at its target. LINK_BASE
 * is the base it was linked at. Our own code. */
#include "w1lib.h"

static int targets[4] = { 10, 20, 30, 40 };
static int *const table[4] = { &targets[0], &targets[1], &targets[2], &targets[3] };
static const char *const words[2] = { "moved", "kept" };

int main(void) {
    for (int i = 0; i < 4; i++)
        if (table[i] != &targets[i] || *table[i] != 10 * (i + 1)) { w1_print("win: reloc FAIL\n"); return 1; }
    uint64_t base = w1_peb()->image_base_address;
    w1_print("win: reloc ok, base ");
    w1_print(words[base == LINK_BASE]);
    w1_print("\n");
    return 0;
}
