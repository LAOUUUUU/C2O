/* What has to be drawn again: at most WS_DAMAGE_MAX boxes (ws.h). Our own code. */
#include "ws.h"

static struct ws_box both(struct ws_box a, struct ws_box b) {
    if (b.x0 < a.x0) a.x0 = b.x0;
    if (b.y0 < a.y0) a.y0 = b.y0;
    if (b.x1 > a.x1) a.x1 = b.x1;
    if (b.y1 > a.y1) a.y1 = b.y1;
    return a;
}
static int64_t area(struct ws_box b) { return (int64_t)(b.x1 - b.x0) * (b.y1 - b.y0); }
/* How much more is drawn with one box around both than with each on its own. */
static int64_t growth(struct ws_box a, struct ws_box b) { return area(both(a, b)) - area(a) - area(b); }

/* Two boxes become one if that is no more to draw (one inside the other, side
 * by side, or a good part of them shared). If there are too many, the two that
 * grow least. Every round leaves one box less, so there are at most as many
 * rounds as boxes. */
void damage_add(struct ws_damage *d, struct ws_box b) {
    if (box_empty(b)) return;
    for (;;) {
        int i = 0;
        while (i < d->n && growth(d->box[i], b) > 0) i++;
        if (i == d->n) {
            if (d->n < WS_DAMAGE_MAX) {
                d->box[d->n++] = b;
                return;
            }
            /* Full. Of all pairs, b's among them (j is n for b itself): */
            int64_t least = INT64_MAX;
            int j = 0;
            for (int k = 0; k < d->n; k++)
                for (int m = k + 1; m <= d->n; m++) {
                    int64_t g = growth(d->box[k], m < d->n ? d->box[m] : b);
                    if (g < least) least = g, i = k, j = m;
                }
            if (j < d->n) {                     /* two old ones: b has the room of one, and the pair goes in anew */
                struct ws_box pair = both(d->box[i], d->box[j]);
                d->box[j] = b;
                b = pair;
            }
        }
        b = both(b, d->box[i]);
        d->box[i] = d->box[--d->n];
    }
}
