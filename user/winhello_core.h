/* What /bin/winhello shows (G9): a plain rectangle with the C2O mark. Pure
 * integer code, also run on the host for the golden frame. Our own code. */
#ifndef C2O_WINHELLO_CORE_H
#define C2O_WINHELLO_CORE_H
#include <stdint.h>

#define WINHELLO_W 640
#define WINHELLO_H 400

/* px: w * h words, 0x00RRGGBB; w and h at least WINHELLO_W and _H. */
void winhello_draw(uint32_t *px, uint32_t w, uint32_t h);
#endif
