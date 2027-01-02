/* A little machine in memory for the window server's host tests: channels,
 * shared memory, a screen, and a clock that moves only when told. The server
 * reaches it through struct ws_sys (fake_sys), programs through the system calls
 * of tests/host/g9/c2o.h, so both run their real code. One descriptor table
 * for everybody. Our own code. */
#ifndef C2O_G9_FAKE_H
#define C2O_G9_FAKE_H
#include "c2o.h"
#include "ws.h"

#define FAKE_PAD 8                     /* pixels after each row of the screen buffer nobody may touch */
#define FAKE_POISON 0xdeadbeefu
#define FAKE_INPUT_READ 32             /* events a read of an input device gives at most (READ_MAX, devdisplay.cpp) */

struct fake {
    uint64_t now;
    int32_t pid;                       /* who makes the system calls */
    /* The server's turn, run when a program has to wait. */
    int (*turn)(void);
    /* The screen: what flush has shown, w * h pixels. */
    uint32_t *shown;
    int32_t w, h;                      /* for the next `screen` */
    uint32_t generation;
    unsigned flushes, flushed_boxes;
    struct ws_box last_box;
    /* What goes wrong: the next so many calls of a kind. */
    int no_pages, no_send, no_recv, no_map, no_state;
    int skip_recv, skip_send;          /* no_recv, no_send count only after so many that work */
    int32_t poor;                      /* no_recv and no_send are for this program's end of a channel alone; 0: for any */
    int send_gone;                     /* the server's sends: refused, with the program still there */
    int flush_result;                  /* given once instead of showing */
    int queue;                         /* so few messages wait for a program at most; 0: as many as the kernel allows */
    uint64_t flush_ns;                 /* so long it takes */
    uint64_t read_at;                  /* when the message a program read last was written */
    int no_watch;                      /* the inputs are refused, as without a thread to watch the loop */
    int screen_result;
    int no_channel, no_shm, no_mmap, no_write;   /* for programs */
    int write_lost;                    /* their writes: refused for good, though the other end is there */
    uint64_t deadline;                 /* the server's last wait's */
    unsigned waits, alives;            /* how often the server asked */
    int32_t waited, waited_write;      /* how many items it had, and how many of them wanted room */
    int sleeps;                        /* a wait with nothing there: the clock goes on to its deadline */
    int32_t dead;                      /* the process that is no more */
    /* What goes on while the server sleeps (NULL: nothing, a wait returns at once). next: when
     * something happens next, ~0: never. happen: it does, and the clock is there. So a wait ends when the
     * real one would: something is ready, or its deadline has come. */
    uint64_t (*next)(void);
    void (*happen)(void);
    int clock_step;                    /* every look at the clock moves it by this */
    int ninputs;                       /* devices there are when the server starts: 1 and 2 are pointers, the others keyboards */
    int no_pointer, no_keyboard;       /* all of them say they are keyboards, or pointers */
    void (*asked)(void);               /* called once, just before a device says what its lights are */
    uint32_t locks;                    /* WIN_MOD_CAPS, WIN_MOD_NUM: the lights */
};
extern struct fake fake;
extern const struct ws_sys fake_sys;

void fake_reset(int32_t w, int32_t h);
int fake_left(void);                   /* descriptors, mappings and blocks still held */
int32_t fake_pipe(void);               /* something that isn't a channel or shared memory */
void fake_ready(int32_t pipe);         /* it can be read now */
int32_t fake_shm(uint64_t claimed);    /* an object of that size without memory behind it: never read it */
int32_t fake_dup(int32_t fd);
int fake_queued(int32_t ch);           /* messages waiting to be read at this end */
int fake_padding_ok(const struct ws_screen *s);
/* Input device n (0 .. ninputs - 1) has this event; it is unplugged. */
void fake_event(int n, struct ws_input e);
void fake_unplug(int n);
#endif
