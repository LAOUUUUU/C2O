/* K8 part b: a program file of more than 6 MiB (initialised data), over
 * the old 4 MiB exec limit: exec reads it into the file view window, not
 * one heap block. Our own code. */
#include "c2o.h"

#define BIG (6u << 20)
static volatile unsigned char blob[BIG] = { [0] = 0xb1, [BIG / 2] = 0x6b, [BIG - 1] = 0x9e };

int main(void) {
    if (blob[0] != 0xb1 || blob[BIG / 2] != 0x6b || blob[BIG - 1] != 0x9e || blob[1] || blob[BIG - 2])
        fail("bigprog", "data", blob[0]);
    print("c2o: user: bigprog: 6 MiB of data loaded\n");
    return 0;
}
