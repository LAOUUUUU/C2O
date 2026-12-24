/* How long one password check takes with C2O's two costs. Not a test. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "auth.h"

int main(void) {
    const struct auth_params *costs[] = { &auth_params_large, &auth_params_small };
    for (int k = 0; k < 2; k++) {
        size_t n = auth_argon2_blocks(costs[k]);
        struct auth_block *mem = calloc(n, sizeof *mem);
        if (!mem) return 1;
        for (size_t i = 0; i < n; i++) mem[i].w[0] = 1;   /* page it in first */
        for (int run = 0; run < 3; run++) {
            uint8_t out[32];
            struct auth_argon2 in = { "a made-up password", "0123456789abcdef", NULL, NULL, 18, 16, 0, 0, *costs[k] };
            struct timespec a, b;
            clock_gettime(CLOCK_MONOTONIC, &a);
            if (auth_argon2id(&in, mem, n, out, 32)) return 1;
            clock_gettime(CLOCK_MONOTONIC, &b);
            printf("m=%u KiB t=%u p=%u: %.1f ms (%02x%02x)\n", costs[k]->m, costs[k]->t, costs[k]->p,
                   (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6, out[0], out[1]);
        }
        free(mem);
    }
    return 0;
}
