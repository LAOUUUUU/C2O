/* c2o-cmd's errors: how one is said, the exit codes (research/native-apps/
 * RESEARCH.md, 1.1), and what the kernel's error numbers mean to a person.
 * Our own code. */
#include <stdarg.h>
#include "c2o_abi.h"
#include "internal.h"

const struct cmd_kind_info cmd_kinds[CMD_KINDS] = {
    [CMD_FAILED] = { 1, "failed", "it didn't work" },
    [CMD_USAGE] = { 2, "usage", "typed wrong, or a yes is missing" },
    [CMD_DENIED] = { 3, "not_allowed", "not allowed: it needs an administrator, or the owner" },
    [CMD_NOT_FOUND] = { 4, "not_found", "there is no such thing" },
    [CMD_UNAVAILABLE] = { 5, "not_available", "not to be had now: no network, no such hardware" },
};

/* text: what the kernel said, behind the pieces; 0: the pieces are all. */
static int say(struct cmd_run *r, enum cmd_kind kind, const char *text, const char *hint, va_list ap) {
    struct cmd_out *o = r->o;
    void (*put)(struct cmd_out *, const char *) = r->json ? cmd_json_text : cmd_text;
    int back = o->fd, some = 0;
    cmd_to(o, 2);
    if (r->json) {
        cmd_put(o, "{\"error\":{\"code\":\"");
        cmd_put(o, cmd_kinds[kind].code);
        cmd_put(o, "\",\"message\":\"");
    } else {
        cmd_name(r, o, r->c);
        cmd_put(o, ": ");
    }
    for (const char *p; (p = va_arg(ap, const char *)); some = 1) put(o, p);
    if (text) {
        if (some) cmd_put(o, ": ");
        put(o, text);
    }
    cmd_put(o, r->json ? "\",\"hint\":\"" : ". ");
    if (hint) {
        put(o, hint);
    } else {
        cmd_put(o, "See: ");
        cmd_name(r, o, r->c);
        cmd_put(o, " --help");
    }
    cmd_put(o, r->json ? "\"}}\n" : "\n");
    cmd_to(o, back);
    return cmd_kinds[kind].exit;
}

int cmd_fail(struct cmd_run *r, enum cmd_kind kind, const char *hint, ...) {
    va_list ap;
    va_start(ap, hint);
    int e = say(r, kind, 0, hint, ap);
    va_end(ap);
    return e;
}

/* The first row that fits wins. The texts of the rows without CMD_NEW are
 * what nc, ping, netinfo, df, mount, umount and hub have always said. */
#define ADMIN "Ask an administrator of this machine to do it."
static const struct cmd_sys sys_rows[] = {
    { C2O_EADDRINUSE, CMD_NET, CMD_FAILED, "address already in use", "Take another port, or end the program that has it." },
    { C2O_EADDRNOTAVAIL, CMD_NET, CMD_FAILED, "not an address of this machine", "See this machine's addresses with: c2o net" },
    { C2O_ENETUNREACH, CMD_NET, CMD_UNAVAILABLE, "no route to that network", "See the addresses and routes with: c2o net" },
    { C2O_EHOSTUNREACH, CMD_NET, CMD_UNAVAILABLE, "no route to that host, or it doesn't answer",
      "Check the address, and that the other machine is on." },
    { C2O_ECONNREFUSED, CMD_NET, CMD_FAILED, "connection refused", "Nothing takes connections there: check the port." },
    { C2O_EDESTADDRREQ, CMD_NET, CMD_FAILED, "no destination", "Give an address." },
    { C2O_ENETDOWN, CMD_NET, CMD_UNAVAILABLE, "the network is down", "See the interfaces with: c2o net" },
    { C2O_ENODEV, CMD_NET, CMD_NOT_FOUND, "no such interface", "See the interfaces with: c2o net" },
    { C2O_ENOTSOCK, CMD_NET, CMD_FAILED, "not a socket", "This is a fault in the command." },
    { C2O_EAFNOSUPPORT, CMD_NET, CMD_UNAVAILABLE, "address family not supported", "Use an address like 10.0.2.2." },
    { C2O_EPROTONOSUPPORT, CMD_NET, CMD_UNAVAILABLE, "protocol not supported", "This kernel can't do that." },
    { C2O_ENOTCONN, CMD_NET, CMD_FAILED, "not connected", "Try again." },
    { C2O_EPROTO, CMD_NET, CMD_FAILED, "protocol error", "The other end doesn't understand us." },
    { C2O_ETIMEDOUT, CMD_NET, CMD_UNAVAILABLE, "the other end doesn't answer",
      "Check the address, and that the other machine is on." },
    { C2O_ECONNRESET, CMD_NET, CMD_FAILED, "connection reset by the other end", "It ended the connection: try again." },
    { C2O_EPIPE, CMD_NET, CMD_FAILED, "the connection is closed", "Connect again." },
    { C2O_EINPROGRESS, CMD_NET, CMD_UNAVAILABLE, "no answer in time", "Try again." },
    { C2O_EMSGSIZE, CMD_NET, CMD_FAILED, "message too big", "Send less at once." },
    { C2O_EAGAIN, CMD_NET, CMD_FAILED, "try again (a limit, or nothing there)", "End programs that use the network, or wait a moment." },
    { C2O_EINVAL, CMD_NET, CMD_FAILED, "invalid argument", "Check the address and the port." },
    { C2O_EINTR, CMD_NET, CMD_FAILED, "interrupted", "Try again." },
    { C2O_EACCES, CMD_NET | CMD_DISK, CMD_DENIED, "permission denied", ADMIN },
    { C2O_EPRIV, CMD_NET | CMD_DISK, CMD_DENIED, "only an administrator may", ADMIN },

    { C2O_ENOENT, CMD_DISK, CMD_NOT_FOUND, "no such file or directory", "Look with: ls" },
    { C2O_ENOTDIR, CMD_DISK, CMD_FAILED, "not a directory", "Give a directory." },
    { C2O_EBUSY, CMD_DISK, CMD_FAILED, "in use", "Close what uses it (an open file, a mount below it), then try again." },
    { C2O_EINVAL, CMD_DISK, CMD_FAILED, "not a mount point, or not something that can be mounted", "See the mounts with: c2o disk" },
    { C2O_EROFS, CMD_DISK, CMD_FAILED, "read-only", "Mount it again for writing." },
    { C2O_EIO, CMD_DISK, CMD_FAILED, "I/O error, or not a valid file system", "Check that it is the right device." },
    { C2O_ENOSPC, CMD_DISK, CMD_FAILED, "no room for another mount", "Unmount one with: c2o disk unmount DIR" },
    { C2O_ENAMETOOLONG, CMD_DISK | CMD_PACK | CMD_NEW, CMD_FAILED, "that name is too long", "Give a shorter one." },
    { C2O_ELOOP, CMD_DISK | CMD_PACK | CMD_NEW, CMD_FAILED, "its links lead in a circle", "Give the real path." },

    { C2O_ESIG, CMD_PACK, CMD_FAILED, "not signed by a key this system trusts", "Get the pack from getc2o.com." },
    { C2O_EBADPACK, CMD_PACK, CMD_FAILED, "not a valid pack (or its module was refused)", "Get the pack again." },
    { C2O_ESTALE, CMD_PACK, CMD_FAILED, "this pack or a newer one was installed before (no going back)", "Install a newer one." },
    { C2O_EEXIST, CMD_PACK, CMD_FAILED, "already installed (remove it first)", "Remove it with: c2o packs remove NAME" },
    { C2O_ENOENT, CMD_PACK, CMD_NOT_FOUND, "not found, or a pack it needs isn't installed",
      "Check the name. See the installed packs with: c2o packs" },
    { C2O_EBUSY, CMD_PACK, CMD_FAILED,
      "in use (a program uses it, another pack needs it, or a module of that name is loaded)", "End what uses it, then try again." },
    { C2O_E2BIG, CMD_PACK, CMD_FAILED, "too big", "This machine can't take it." },
    { C2O_ENOSPC, CMD_PACK, CMD_FAILED, "out of memory", "End some programs, then try again." },
    { C2O_EPRIV, CMD_PACK | CMD_NEW, CMD_DENIED, "only an administrator may", ADMIN },
    { C2O_EACCES, CMD_PACK | CMD_NEW, CMD_DENIED, "permission denied", ADMIN },
    { C2O_EINVAL, CMD_PACK | CMD_NEW, CMD_FAILED, "that can't be a pack's name", "See the installed packs with: c2o packs" },
    { C2O_EISDIR, CMD_PACK | CMD_NEW, CMD_FAILED, "that is a directory", "Give a .c2pack file." },
    { C2O_ENOTDIR, CMD_PACK | CMD_NEW, CMD_NOT_FOUND, "no such file", "Look with: ls" },

    { C2O_ENOMEM, CMD_ANY, CMD_FAILED, "out of memory", "End some programs, then try again." },
};

const struct cmd_sys *cmd_sys_find(enum cmd_area area, long e, int old) {
    for (size_t i = 0; i < sizeof sys_rows / sizeof sys_rows[0]; i++) {
        const struct cmd_sys *s = &sys_rows[i];
        if (s->e == e && (s->area & (int)area) && !(old && (s->area & CMD_NEW))) return s;
    }
    return 0;
}

int cmd_fail_sys(struct cmd_run *r, enum cmd_area area, long e, ...) {
    const struct cmd_sys *s = cmd_sys_find(area, e, 0);
    char other[8 + CMD_NUM] = "error -";
    if (!s) cmd_dec(other + 7, e < 0 ? 0 - (uint64_t)e : (uint64_t)e);
    va_list ap;
    va_start(ap, e);
    int x = say(r, s ? s->kind : CMD_FAILED, s ? s->text : other, s ? s->hint : 0, ap);
    va_end(ap);
    return x;
}

int cmd_confirm(struct cmd_run *r, const char *what, const char *name) {
    struct cmd_out *o = r->o;
    if (r->yes) return 0;
    if (!o->io->terminal(0))
        return cmd_fail(r, CMD_USAGE, "To do it anyway, add --yes", "this can't be undone, and nobody is here to ask", CMD_END);
    cmd_to(o, 2);
    cmd_put(o, what);
    cmd_put(o, "'");
    cmd_text(o, name);
    cmd_put(o, "'? This can't be undone. [y/N] ");
    cmd_flush(o);
    /* The whole line is taken, or its rest would be the shell's next one. */
    static const char yes[] = "yes";
    size_t n = 0;
    int same = 1, ended = 0;
    while (!ended) {
        char b[32];
        long got = o->io->read(0, b, sizeof b);
        if (got <= 0) break;
        for (long i = 0; i < got && !ended; i++) {
            if (b[i] == '\n') {
                ended = 1;
            } else {
                same &= n < 3 && (b[i] | 32) == yes[n];
                n++;
            }
        }
    }
    int go = ended && same && (n == 1 || n == 3);
    if (!go) cmd_put(o, "Nothing was changed.\n");
    cmd_to(o, 1);
    return go ? 0 : cmd_kinds[CMD_FAILED].exit;
}
