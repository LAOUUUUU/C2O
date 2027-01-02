/* When a frame is made, who is told of it, and how long it took (G9.3; pace.c).
 * ws.pace and ws_surface.pace_own. Our own code. */
#ifndef C2O_WS_PACE_H
#define C2O_WS_PACE_H
#include "ws.h"

#define PACE_EVERY_NS  16666667ull             /* 60 frames a second */
#define PACE_WINDOW_NS 7000000ull              /* at first: how long before its time a frame is begun */
#define PACE_SLACK_NS  1000000ull              /* later: what 95 of 100 frames took, and this */
#define PACE_RECENT    64                      /* the frames that says it for */

enum { PACE_COMPOSE, PACE_FLUSH, PACE_WORK,     /* WORK: both */
       PACE_POINTER, PACE_KINDS };              /* from the device's event until the pointer is there on the screen */
/* Times in us: every one up to 15, then 16 steps for each doubling. */
#define PACE_STEPS 272
struct pace {
    /* Frames have times: the multiples of `every` on the monotonic clock. The
     * screen has none of its own to wait for (it says only that it took a frame).
     * 0: no pace, every turn may show (tests). */
    uint64_t every;
    uint64_t window;
    uint64_t made, next;                       /* the last time a frame was made for, as a multiple, and the one
                                                * there is something to show for; 0: none */
    uint64_t told;                             /* the first for which somebody in `waiting` has to be told; it may be too early */
    struct ws_surface *waiting, *last;         /* surfaces with FRAME requests to answer, in the order they came */
    uint64_t recent[PACE_RECENT];              /* the last frames' work, ns */
    uint32_t n;                                /* frames in the tables */
    uint32_t took[PACE_KINDS][PACE_STEPS];
};

/* For each surface that has shown something or asked for a frame; from the
 * program's room. */
struct pace_surface {
    struct ws_surface *next, *prev;            /* pace.c: in `waiting` */
    int waits;
    uint64_t due, told;                        /* the time it is told with, and the last one it was */
    /* scene.c: how its content was laid out when it was last drawn. If that
     * hasn't changed, a program's DAMAGE is all there is to draw. */
    struct win_rect src;
    int32_t dst_w, dst_h;
    uint32_t scale, format, w, h;
    int left_out;                              /* scene_choose: too much of its program's is over it */
};

void pace_open(struct pace *p);
void pace_change(struct ws *w, const struct ws_change *ch);   /* before the scene's: it gives pace_own */
/* When the next frame is to be begun: WS_NEVER if there is nothing to show and
 * nobody to answer. */
uint64_t pace_due(struct ws *w);
void pace_hurry(struct ws *w);                 /* the pointer moved: if there was no frame for the running time, now */
/* A frame was made (or there was only somebody to answer): begun at t0, composed
 * by t1, with the screen at t2. Everyone who asked is told. */
void pace_made(struct ws *w, int drawn, uint64_t t0, uint64_t t1, uint64_t t2);
void pace_moved(struct pace *p, uint64_t ns);  /* the pointer's move is on the screen, so long after it was made (seat.c) */
uint32_t pace_took(const struct pace *p, int kind, uint32_t percent);   /* us: this many of 100 took no longer */
#endif
