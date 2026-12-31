/* c2o-cmd: what every typed command shares (decision 038, the rules of
 * research/native-apps/RESEARCH.md section 1): one table of commands, one
 * parser, one help, one form of error with one set of exit codes, columns,
 * sizes, a JSON writer, and one place that cleans text we didn't write
 * before a terminal gets it. Our own code. Freestanding: no memory of its
 * own, no system calls (struct cmd_io has the three it needs), nothing from
 * outside. docs/modules/commands.md describes it. */
#ifndef C2O_CMD_H
#define C2O_CMD_H
#include <stddef.h>
#include <stdint.h>

/* ---- output ----
 * Collected and written in whole lines, as many as fit at once: lines from
 * programs running at the same time don't mix, and a page of help is one
 * write. What a person should see before the command goes on (a question, a
 * ping's answer) needs cmd_flush. */
struct cmd_io {
    int (*write)(int fd, const void *b, size_t n);         /* all of it: 0, or it could not */
    long (*read)(int fd, void *b, size_t n);               /* bytes, 0 at the end, negative: an error */
    int (*terminal)(int fd);                               /* does a person sit there? */
};
struct cmd_out {
    const struct cmd_io *io;
    int fd;
    size_t used;
    int failed;                                            /* something meant for fd 1 could not be written */
    char buf[1024];
};
void cmd_flush(struct cmd_out *o);
void cmd_to(struct cmd_out *o, int fd);                    /* what comes next goes to fd */
void cmd_put(struct cmd_out *o, const char *s);            /* our own text, as it is */
void cmd_num(struct cmd_out *o, uint64_t v);

/* ---- text from outside ----
 * Names from disks, packs and people, words typed at us, bytes from the
 * network: a terminal must never obey them. Control characters (C0, DEL,
 * C1), what turns the writing direction or can't be seen (U+00AD, 061C, 115F,
 * 180E, 200B-200F, 2028-202E, 2060-206F, 3164, FEFF, FFF9-FFFB, E0000-E007F) and bytes that aren't UTF-8 are shown as \x1b
 * or \u{202e}. A backslash stays itself, so the marks are for people to
 * read, not for programs to take apart: those have --json. */
void cmd_text(struct cmd_out *o, const char *s);
size_t cmd_width(const char *s);                           /* columns cmd_text takes */
/* The same for a stream in pieces: characters cut by the end of a piece
 * are kept for the next. Line ends (also CR LF) and tabs stay. */
struct cmd_clean { uint8_t held[4], n; };
void cmd_clean_more(struct cmd_clean *c, struct cmd_out *o, const void *b, size_t n);
void cmd_clean_end(struct cmd_clean *c, struct cmd_out *o);

/* ---- numbers ---- */
#define CMD_NUM 24
char *cmd_dec(char out[CMD_NUM], uint64_t v);
char *cmd_size(char out[CMD_NUM], uint64_t bytes);         /* "999 B", "1.2 GB", "38 MB": decimal units */
/* A whole word as a decimal number up to max: 0 or -1. */
int cmd_number(const char *s, uint64_t max, uint64_t *out);

/* ---- columns ----
 * Without memory of its own: the caller goes through its rows twice, first
 * with o = 0 (which only measures), then to print. Cells are cleaned. */
struct cmd_col {
    const char *head;
    int right;
    size_t width;
};
void cmd_row(struct cmd_out *o, struct cmd_col *col, int n, const char *const *cell);
void cmd_heads(struct cmd_out *o, struct cmd_col *col, int n);

/* ---- JSON ----
 * One object on fd 1, its first field the schema. key is 0 inside a list.
 * Strings are escaped so that no terminal obeys them either; bytes that
 * aren't UTF-8 become U+FFFD. */
struct cmd_json {
    struct cmd_out *o;
    uint32_t some, list;                                   /* a bit for each level: has a member; is a list */
    int depth;
};
#define CMD_JSON_DEPTH 16
void cmd_json_start(struct cmd_json *j, struct cmd_out *o, const char *schema);
void cmd_json_object(struct cmd_json *j, const char *key);
void cmd_json_list(struct cmd_json *j, const char *key);
void cmd_json_close(struct cmd_json *j);
void cmd_json_str(struct cmd_json *j, const char *key, const char *s);
void cmd_json_num(struct cmd_json *j, const char *key, uint64_t v);
void cmd_json_bool(struct cmd_json *j, const char *key, int v);
void cmd_json_null(struct cmd_json *j, const char *key);
void cmd_json_end(struct cmd_json *j);                     /* closes what is open, and the line */

/* ---- commands ---- */
struct cmd_flag {
    const char *name;                                      /* without the -- */
    const char *value;                                     /* what follows it ("COUNT"), or 0 */
    const char *help;
    uint64_t min, max;                                     /* of the value: all are numbers so far */
    char letter;                                           /* or 0 */
};
#define CMD_FLAGS 8                                        /* most flags of one command */

struct cmd_run;
struct cmd {
    const char *words;                                     /* "net ping"; "": the program alone */
    const char *args;                                      /* "HOST PORT", "[WORD...]", or "" */
    const char *summary;                                   /* one line, for lists */
    const char *more;                                      /* whole lines for its own help, or 0 */
    const struct cmd_flag *flag;
    uint8_t flags, min, max;                               /* how many flags; how many words it takes */
    uint8_t opts;                                          /* CMD_* below */
    const char *example[3];
    const char *old, *old_args;                            /* its short name (its first word is the program's), or 0 */
    int (*run)(struct cmd_run *r);
    /* What that program does with its own argv (whole). Set in one command
     * for each short name; a short name takes and prints what it always did. */
    int (*run_old)(struct cmd_run *r, int argc, char **argv);
};
#define CMD_JSON  1                                        /* knows --json */
#define CMD_ASKS  2                                        /* knows --yes: it can't be undone (cmd_confirm) */
#define CMD_PATHS 4                                        /* its words are paths with a '/': any other is a
                                                            * mistyped word, for a command with others below it */
struct cmd_table {
    const char *name, *about;
    const struct cmd *cmd;                                 /* the first one has words "" */
    int n;
};

/* A command being run. */
struct cmd_run {
    struct cmd_out *o;
    const struct cmd_table *t;
    const struct cmd *c;
    const char *old;                                       /* started by this short name, or 0 */
    int json, yes;
    uint32_t given;                                        /* a bit for each flag that was there */
    uint64_t val[CMD_FLAGS];
    int argc;                                              /* its words, without flags */
    char **argv;
};

/* Runs what argv asks for: the exit code (1 also when the answer couldn't be
 * written). argv's order changes. --version anywhere is the command
 * "version", if the table has one. */
int cmd_main(const struct cmd_table *t, struct cmd_out *o, int argc, char **argv);
/* The command for exactly these words, or 0. */
const struct cmd *cmd_find(const struct cmd_table *t, int argc, char *const *argv);
/* "There is no such word", with what is close to it: an exit code. */
int cmd_unknown(struct cmd_run *r, const struct cmd *under, const char *word);

void cmd_help(struct cmd_run *r, const struct cmd *c);     /* a command's own page */
void cmd_help_old(struct cmd_run *r, const struct cmd *c); /* what its short name takes */
void cmd_list(struct cmd_run *r);                          /* every command */
void cmd_exit_codes(struct cmd_run *r);

/* ---- errors ----
 * One line on fd 2: "<command>: <what happened>. <what to do>", or with
 * --json {"error":{"code","message","hint"}}. The pieces of what happened
 * end with (char *)0 and are cleaned. The hint is our own text, whole; 0:
 * "See: <command> --help". Each returns the exit code. */
enum cmd_kind { CMD_FAILED, CMD_USAGE, CMD_DENIED, CMD_NOT_FOUND, CMD_UNAVAILABLE, CMD_KINDS };
struct cmd_kind_info { int exit; const char *code, *text; };
extern const struct cmd_kind_info cmd_kinds[CMD_KINDS];
#define CMD_END ((const char *)0)
int cmd_fail(struct cmd_run *r, enum cmd_kind kind, const char *hint, ...);

/* What a negative C2O_E* means where it came from, in one table. */
enum cmd_area { CMD_NET = 1, CMD_DISK = 2, CMD_PACK = 4, CMD_ANY = 7, CMD_NEW = 8 };
struct cmd_sys {
    int e;
    int area;                                              /* CMD_NEW: the short names don't know this row */
    enum cmd_kind kind;
    const char *text, *hint;
};
/* The row, or 0. old: only what the short names always said. */
const struct cmd_sys *cmd_sys_find(enum cmd_area area, long e, int old);
/* "<pieces>: <text>", with the row's hint. */
int cmd_fail_sys(struct cmd_run *r, enum cmd_area area, long e, ...);

/* For what can't be undone: 0 to go on, else the exit code to end with. The
 * question goes to fd 2: fd 1 is for the answer.
 * Asks the person at the terminal; without one it takes --yes. */
int cmd_confirm(struct cmd_run *r, const char *what, const char *name);
#endif
