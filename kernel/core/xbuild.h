/* A build in progress (exec.c, for process.c only): the context hooks see,
 * plus the space being filled. Private: modules only ever get the
 * struct exec_ctx at its start. */
#ifndef C2O_XBUILD_H
#define C2O_XBUILD_H
#include "exec.h"
#include "uvm.h"

#define XBUILD_MAGIC 0x584255494c44ull   /* "XBUILD": a live build */

/* Steps, in order; exec_* services check they are called in one that
 * allows them. */
enum { XB_LOAD = 0, XB_FIXUP, XB_SETUP, XB_STACK, XB_DONE };

struct exec_build {
    struct exec_ctx x;          /* first: hooks get &b->x */
    uint64_t magic;             /* XBUILD_MAGIC while hooks may use it */
    int stage;                  /* XB_* */
    int extra;                  /* exec_load_image calls so far */
    int counted;                /* caller->building was raised for this build */
    struct uvm vm;              /* the space being built */
    void *file;                 /* the main program file while it is needed */
    size_t len;
    struct exec_image *img;
    uint64_t commit, stack_lo;  /* the mapped stack bytes; the lowest stack address */
};

/* Build the space for req (its strings in kernel memory, args non-empty)
 * for proc (new, or the one exec'ing), asked by caller (0: the kernel).
 * 0, or a negative C2O_E* error. Either way call exec_build_end: with ok 1
 * after the caller took b->vm, b->x.pers and b->x.pers_data, with 0 to
 * throw everything away (the exit hook gets pers_data, PERS_EXIT_ABORT). */
int exec_build(struct exec_build *b, const struct spawn_req *req, struct process *proc, struct process *caller,
               uint32_t flags);
void exec_build_end(struct exec_build *b, int ok);
#endif
