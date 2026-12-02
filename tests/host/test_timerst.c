/* Host tests for timer descriptors' arithmetic (kernel/include/timerst.h,
 * K11b): how many times one expired, what a read takes, when to wake next. */
#include "check.h"
#include "timerst.h"

#define NEVER (~0ull)

int main(void) {
    struct timerst t;
    timerst_set(&t, NEVER, 0);
    CHECK(timerst_pending(&t, 0) == 0 && timerst_pending(&t, NEVER) == 0 && timerst_next(&t) == NEVER);
    /* one shot */
    timerst_set(&t, 1000, 0);
    CHECK(timerst_pending(&t, 999) == 0 && timerst_next(&t) == 1000);
    CHECK(timerst_pending(&t, 1000) == 1 && timerst_pending(&t, 5000) == 1);
    CHECK(timerst_take(&t, 999) == 0);
    CHECK(timerst_take(&t, 2000) == 1 && timerst_take(&t, 3000) == 0);
    CHECK(timerst_pending(&t, NEVER) == 0 && timerst_next(&t) == NEVER);
    /* periodic: missed ones are counted, the next stays on the grid */
    timerst_set(&t, 1000, 100);
    CHECK(timerst_pending(&t, 1000) == 1 && timerst_pending(&t, 1099) == 1 && timerst_pending(&t, 1100) == 2);
    CHECK(timerst_take(&t, 1350) == 4 && timerst_next(&t) == 1400);
    CHECK(timerst_pending(&t, 1399) == 0 && timerst_take(&t, 1400) == 1 && timerst_next(&t) == 1500);
    /* set again starts over */
    timerst_set(&t, 5, 0);
    CHECK(timerst_pending(&t, 5) == 1 && timerst_next(&t) == 5);
    timerst_set(&t, 0, 0);
    CHECK(timerst_pending(&t, 0) == 1);   /* already due */
    /* far ends: no wrap */
    timerst_set(&t, NEVER - 10, 100);
    CHECK(timerst_next(&t) == NEVER - 10 && timerst_take(&t, NEVER - 1) == 1 && timerst_next(&t) == NEVER);
    timerst_set(&t, 0, 1);
    CHECK(timerst_take(&t, NEVER - 1) == NEVER && timerst_next(&t) == NEVER);
    /* random against a walk */
    uint64_t r = 88172645463325252ull;
    for (int i = 0; i < 20000; i++) {
        r ^= r << 13; r ^= r >> 7; r ^= r << 17;
        uint64_t first = r % 500, period = 1 + (r >> 20) % 40, now = 0, seen = 0, want = 0;
        timerst_set(&t, first, period);
        for (int k = 0; k < 5; k++) {
            r ^= r << 13; r ^= r >> 7; r ^= r << 17;
            uint64_t to = now + r % 300;
            for (uint64_t x = now ? now + 1 : 0; x <= to; x++) want += x >= first && (x - first) % period == 0;
            now = to ? to : now;
            seen += timerst_take(&t, now);
            CHECK(to == 0 || seen == want);
            if (to == 0) { seen = want = 0; timerst_set(&t, first, period); now = 0; }
            CHECK(timerst_next(&t) > now || (now == 0 && first == 0));
        }
        if (check_failures) break;
    }
    CHECK_DONE("timerst");
}
