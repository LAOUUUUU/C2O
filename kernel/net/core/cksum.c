/* The Internet checksum (RFC 1071) and its incremental update (RFC 1624,
 * equation 3). Our own code. */
#include "internal.h"

/* Fold the carries back in, so that a sum can be taken further. */
static uint32_t fold(uint64_t sum)
{
    while (sum >> 16)
        sum = (sum & 0xffff) + (sum >> 16);
    return (uint32_t)sum;
}

uint32_t ck_add(uint32_t sum, const void *p, size_t n)
{
    const uint8_t *b = p;
    uint64_t s = sum;
    for (; n >= 2; n -= 2, b += 2)
        s += get16(b);
    if (n)
        s += (uint32_t)b[0] << 8;
    return fold(s);
}

uint16_t ck_finish(uint32_t sum) { return (uint16_t)~fold(sum); }
uint16_t ck_of(const void *p, size_t n) { return ck_finish(ck_add(0, p, n)); }

uint16_t ck_update16(uint16_t ck, uint16_t oldw, uint16_t neww)
{
    return ck_finish((uint32_t)(uint16_t)~ck + (uint16_t)~oldw + neww);
}

uint16_t ck_update32(uint16_t ck, uint32_t oldv, uint32_t newv)
{
    ck = ck_update16(ck, (uint16_t)(oldv >> 16), (uint16_t)(newv >> 16));
    return ck_update16(ck, (uint16_t)oldv, (uint16_t)newv);
}

uint32_t ck_pseudo4(uint32_t src, uint32_t dst, uint8_t proto, uint16_t len)
{
    return fold((uint64_t)(src >> 16) + (src & 0xffff) + (dst >> 16) + (dst & 0xffff) + proto + len);
}
