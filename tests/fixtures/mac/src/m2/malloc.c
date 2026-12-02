/* M2 fixture: malloc, calloc, realloc and free in many sizes; contents
 * checked, a sum printed (the same on macOS and C2O). Our own code. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N 2000

int main(void) {
    static unsigned char *p[N];
    static size_t sz[N];
    unsigned long sum = 0, seed = 12345;
    int bad = 0;
    for (int round = 0; round < 6; round++) {
        for (int i = 0; i < N; i++) {
            seed = seed * 6364136223846793005ul + 1442695040888963407ul;
            size_t want = (seed >> 33) % (i % 50 == 0 ? 300000 : 700);
            if (p[i]) {
                for (size_t k = 0; k < sz[i]; k++)
                    if (p[i][k] != (unsigned char)(i + k)) bad++;
                if (seed & 1) {
                    free(p[i]);
                    p[i] = 0;
                    continue;
                }
                unsigned char *q = realloc(p[i], want + 1);
                size_t keep = sz[i] < want + 1 ? sz[i] : want + 1;
                for (size_t k = 0; k < keep; k++)
                    if (q[k] != (unsigned char)(i + k)) bad++;
                p[i] = q;
            } else {
                p[i] = (seed & 2) ? calloc(want + 1, 1) : malloc(want + 1);
                if (seed & 2)
                    for (size_t k = 0; k <= want; k++)
                        if (p[i][k]) bad++;
            }
            if (!p[i] || ((unsigned long)p[i] & 15)) bad++;
            sz[i] = want + 1;
            for (size_t k = 0; k < sz[i]; k++) p[i][k] = (unsigned char)(i + k);
            sum += sz[i];
        }
    }
    for (int i = 0; i < N; i++) free(p[i]);
    void *big = malloc(16 << 20);
    memset(big, 0x5a, 16 << 20);
    free(big);
    printf("malloc: %lu bytes asked for, %d problems\n", sum, bad);
    return bad != 0;
}
