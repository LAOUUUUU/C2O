/* The text demo's page (G7): laid out with c2o-text and drawn with c2o-gfx,
 * shared by /bin/textdemo (user/textdemo.c) and the host replay that makes
 * its golden frames (tests/host/g7/textdemo_replay.c), so the screen in
 * QEMU and the host's frame are the same pixels. Our own code. */
#ifndef C2O_TEXTDEMO_CORE_H
#define C2O_TEXTDEMO_CORE_H
#include <stddef.h>
#include <stdint.h>
#include "layout.h"

#define TEXTDEMO_BLOCKS 32

struct textdemo_block {
    txt_layout l;
    int32_t x, y;                  /* 1/64 px */
    uint32_t select_from, select_to, caret; /* bytes; caret UINT32_MAX: none */
};

struct textdemo {
    txt_font ui, mono;
    const txt_font *after_ui[1], *after_mono[1]; /* each font's fallback */
    struct textdemo_block block[TEXTDEMO_BLOCKS];
    uint32_t nblocks, width, height;
};

/* Opens the two fonts (kept, not copied). 0 or a TXT_ error. */
int textdemo_open(struct textdemo *d, const void *ui, size_t ui_len, const void *mono, size_t mono_len);
/* Lays the page out for a screen of this size. 0 or a TXT_ error. */
int textdemo_layout(struct textdemo *d, uint32_t width, uint32_t height, const gfx_allocator *al);
/* Draws the whole page. 0 or the first TXT_ error. */
int textdemo_paint(const struct textdemo *d, gfx_canvas *canvas, txt_cache *cache);
void textdemo_free(struct textdemo *d);

#endif
