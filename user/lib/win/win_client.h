/* c2o-win for programs: connect to the window server, send requests, receive
 * events (win_proto.h; the messages themselves go through win_codec.h).
 *
 *     static struct win_client c;
 *     win_connect(&c, win_env_fd(envp), "org.example.app");
 *     uint32_t window = win_window(&c);          a CONFIGURE will come for it
 *     while ((r = win_event(&c, &ev, ~0ull)) == 1) switch (ev.op) { ... }
 *     win_close(&c);
 *
 * Requests are collected in one packet and sent by win_send, or whenever
 * win_event has to wait, so everything about one frame arrives together. Nothing
 * here waits for the server but win_event (until its deadline) and win_connect
 * (for room to say hello). One thread. Our own code. */
#ifndef C2O_WIN_CLIENT_H
#define C2O_WIN_CLIENT_H
#include "win_codec.h"

/* How a program finds the server: a descriptor in the environment,
 * "C2O_WIN=3". To connect, a program makes a channel, writes HELLO into it
 * and sends its other end through that descriptor, in a message with no bytes.
 * Nothing ever comes back that way. */
#define WIN_ENV "C2O_WIN="
int32_t win_env_fd(char *const *envp);         /* -1: there is no window server */

#define WIN_LOST (-100)        /* the connection is gone: no result of a system call is this */

struct win_client {
    int32_t ch;                                /* our end; may be waited on beside win_event */
    int32_t server;                            /* the server's pid, once something came from it */
    uint32_t server_uid;
    uint64_t server_privs;
    uint32_t last_id;                          /* one count for every kind of id */
    struct win_welcome welcome;                /* version 0: it hasn't come yet */
    const struct win_state *state;             /* the state page, from WELCOME on */
    struct win_fatal fatal;                    /* code not 0: why the server ended it */
    struct win_writer out;
    uint64_t pong;                             /* a PING to answer; 0: none */
    int no_memory;                             /* the kernel had none for the packet: waiting for room is no use */
    struct win_reader in;
    int reading;
    uint8_t *room;                             /* a packet each way */
    int32_t in_fds[WIN_PACKET_FDS];
};

/* 0, or a C2O_E* error (then there is nothing to close). connect_fd stays the
 * caller's: it is good for another connection later. */
int win_connect(struct win_client *c, int32_t connect_fd, const char *app_id);
void win_close(struct win_client *c);

/* One request into the packet, as win_put: 0, WIN_C_FULL (the server hasn't
 * taken the last packet: handle events, then try again), WIN_LOST, or the enum
 * win_error the server would answer. On 0 the descriptors are the library's. */
int win_add(struct win_client *c, uint16_t op, const void *fixed, const struct win_piece *pieces, unsigned npieces,
            const int32_t *fds, unsigned nfds);
int win_send(struct win_client *c);            /* 0: on its way; 1: no room yet, win_event sends it; WIN_LOST */

/* PINGs are answered here, with the next packet that goes out: who asks for events is alive.
 * The next event: 1, 0 at the deadline (monotonic ns; 0: only look, ~0: none),
 * WIN_LOST, or C2O_EINTR. `ev` holds until the next call. Descriptors in it are
 * the caller's to close, except WELCOME's, which is used here. */
int win_event(struct win_client *c, struct win_record *ev, uint64_t deadline);

/* ---- windows and pictures ---- */
uint32_t win_new_id(struct win_client *c);
uint32_t win_window(struct win_client *c);     /* a new window's id, or 0 if it can't be asked for (see win_add) */

/* A picture in shared memory: one pool with one buffer, so its memory can go
 * back on its own. `busy` is for the program: set it with a commit, clear it at
 * BUFFER_RELEASE. That comes once, when no surface shows the picture or has it
 * attached any more: while it is shown again, or in a second window, it stays
 * busy, however often it was committed. */
struct win_picture {
    uint32_t id;
    uint32_t w, h, stride;                     /* pixels, pixels, bytes */
    uint32_t *px;                              /* cleared at first */
    uint64_t bytes;
    int busy;
};
/* format: WIN_XRGB8888 or WIN_ARGB8888. 0, a C2O_E* error or win_add's. */
int win_picture_new(struct win_client *c, struct win_picture *p, uint32_t w, uint32_t h, uint32_t format);
void win_picture_free(struct win_picture *p);  /* our mapping only; the server's goes with the connection */
/* All of p, one pixel to one of the screen's at scale 1, as the window's
 * content: ATTACH, DAMAGE, COMMIT, all three or none. configure: the CONFIGURE it
 * answers, or 0. As win_add. */
int win_show(struct win_client *c, uint32_t surface, const struct win_picture *p, uint32_t configure);
#endif
