/* c2o-text: strict UTF-8 decoding. The well-formed byte ranges are those of
 * the Unicode Standard's table of well-formed UTF-8 (chapter 3). */
#include "ucd.h"

size_t txt_utf8_next(const char *text, size_t len, size_t at, uint32_t *cp) {
    const unsigned char *s = (const unsigned char *)text;
    *cp = 0xFFFD;
    if (at >= len)
        return len;
    uint32_t lead = s[at++];
    if (lead < 0x80) {
        *cp = lead;
        return at;
    }
    /* The second byte's range excludes overlong forms (E0, F0), surrogates
     * (ED) and values above 0x10FFFF (F4). */
    unsigned more, low = 0x80, high = 0xBF;
    uint32_t value;
    if (lead >= 0xC2 && lead <= 0xDF) {
        more = 1;
        value = lead & 0x1F;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        more = 2;
        value = lead & 0x0F;
        if (lead == 0xE0)
            low = 0xA0;
        if (lead == 0xED)
            high = 0x9F;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        more = 3;
        value = lead & 0x07;
        if (lead == 0xF0)
            low = 0x90;
        if (lead == 0xF4)
            high = 0x8F;
    } else {
        return at;
    }
    while (more--) {
        if (at >= len || s[at] < low || s[at] > high)
            return at;
        value = (value << 6) | (s[at++] & 0x3F);
        low = 0x80;
        high = 0xBF;
    }
    *cp = value;
    return at;
}
