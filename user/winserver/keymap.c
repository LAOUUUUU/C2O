/* What a key types (seat.h): the US layout, the only one so far. A code names a
 * position; which character is printed there is from the usage table for
 * keyboards in the USB HID usage tables (docs/CLEANROOM.md). Our own table. */
#include "seat.h"

/* The characters of consecutive codes, alone and with Shift. Each row says something of 13
 * codes, where it has no character too: the later row holds. */
static const struct { uint8_t first; char alone[13], shift[13]; } rows[] = {
    { 2, "1234567890-=", "!@#$%^&*()_+" },
    { 16, "qwertyuiop[]", "QWERTYUIOP{}" },
    { 30, "asdfghjkl;'`", "ASDFGHJKL:\"~" },
    { 43, "\\zxcvbnm,./", "|ZXCVBNM<>?" },
    { 55, "*", "*" },                          /* the keypad's */
    { 57, " ", " " },
    { 74, "-", "-" },
    { 78, "+", "+" },
    { 86, "\\", "|" },                         /* the key some keyboards have beside the left Shift */
    { 98, "/", "/" },
};
/* The keypad's others, 71 to 83, type only with Num Lock. */
static const char keypad[] = "789-456+1230.";

uint32_t keymap_mod(uint32_t code) {
    switch (code) {
    case 42: case 54: return WIN_MOD_SHIFT;
    case 29: case 97: return WIN_MOD_CTRL;
    case 56: case 100: return WIN_MOD_ALT;
    case 125: case 126: return WIN_MOD_SUPER;
    default: return 0;
    }
}

struct keymap_key keymap_us(uint32_t code, uint32_t mods) {
    struct keymap_key k = { 0 };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        uint32_t n = code - rows[i].first;     /* below the first: huge */
        if (n >= sizeof rows[i].alone) continue;
        k.sym = (uint8_t)rows[i].alone[n];
        k.sym_shift = (uint8_t)rows[i].shift[n];
    }
    if (!k.sym && code >= 71 && code <= 83 && (mods & WIN_MOD_NUM)) k.sym = k.sym_shift = (uint8_t)keypad[code - 71];
    if (mods & (WIN_MOD_CTRL | WIN_MOD_ALT | WIN_MOD_SUPER)) return k;     /* a shortcut, no text */
    int shift = (mods & WIN_MOD_SHIFT) != 0;
    if (k.sym >= 'a' && (mods & WIN_MOD_CAPS)) shift = !shift;     /* the letters are the last of ASCII that a key has alone */
    k.types = shift ? k.sym_shift : k.sym;
    return k;
}
