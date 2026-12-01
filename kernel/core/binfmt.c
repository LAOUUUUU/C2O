/* The binary format registry (binfmt.h). Our own code. Formats register at
 * boot, before any process starts; K7's loadable modules will need a lock
 * here. */
#include "binfmt.h"

static const struct binfmt *formats[BINFMT_MAX];
static int nformats;

int binfmt_register(const struct binfmt *fmt) {
    if (!fmt || !fmt->name || !fmt->probe || !fmt->load || nformats == BINFMT_MAX) return -1;
    for (int i = 0; i < nformats; i++)
        if (formats[i] == fmt) return -1;
    formats[nformats++] = fmt;
    return 0;
}

const struct binfmt *binfmt_find(const void *head, size_t len) {
    if (!head) return 0;
    if (len > BINFMT_PROBE_BYTES) len = BINFMT_PROBE_BYTES;
    for (int i = 0; i < nformats; i++)
        if (formats[i]->probe(head, len)) return formats[i];
    return 0;
}

void binfmt_reset(void) { nformats = 0; }
