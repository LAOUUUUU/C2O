/* Lock-rank bookkeeping (see lockrank.h). Our own code. */
#include "lockrank.h"

int lockrank_acquire(struct lockrank *s, uint8_t rank, const void *lock, int *conflict) {
    if (s->n && rank <= s->rank[s->n - 1]) {
        /* Report the lowest held entry that's in the way. */
        int i = s->n - 1;
        while (i > 0 && s->rank[i - 1] >= rank) i--;
        *conflict = i;
        return -1;
    }
    if (s->n == LOCKRANK_DEPTH) return -2;
    s->rank[s->n] = rank;
    s->lock[s->n] = lock;
    s->n++;
    return 0;
}

int lockrank_release(struct lockrank *s, const void *lock) {
    for (int i = s->n - 1; i >= 0; i--) {
        if (s->lock[i] != lock) continue;
        for (int j = i; j + 1 < s->n; j++) {
            s->rank[j] = s->rank[j + 1];
            s->lock[j] = s->lock[j + 1];
        }
        s->n--;
        return 0;
    }
    return -1;
}

uint8_t lockrank_highest(const struct lockrank *s) { return s->n ? s->rank[s->n - 1] : 0; }
