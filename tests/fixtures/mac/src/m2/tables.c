/* M2 fixture: rebases (tables of string and function pointers, a struct
 * with pointers), a bind with an addend, the stack guard and fortified
 * string calls, ctype macros and a big stack frame (___chkstk_darwin). Our own code. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int twice(int x) { return 2 * x; }
static int square(int x) { return x * x; }
static const char *const names[] = { "zero", "one", "two", "three" };
static int (*const ops[])(int) = { twice, square };
struct node { const char *name; const struct node *next; };
static const struct node c = { "c", 0 }, b = { "b", &c }, a = { "a", &b };
/* A pointer 8 bytes past an imported variable: a bind with an addend. */
static char *const past_stderr = (char *)&__stderrp + 8;
/* Read through a volatile pointer, so clang can't fold the difference. */
static char *const *volatile past_ref = &past_stderr;

/* main's return goes through libSystem's exit: atexit handlers run, then
 * stdio is flushed (the last line has no newline). */
static void bye(void) { printf("tables: atexit handler ran, unflushed tail follows\ntables: tail"); }

static int big_frame(int k) {
    volatile char big[100000];
    for (int i = 0; i < (int)sizeof big; i += 4096) big[i] = (char)(i + k);
    return big[4096] + big[0];
}

int main(int argc, char **argv) {
    (void)argv;
    for (int i = 0; i < 4; i++) printf("tables: names[%d] = %s\n", i, names[i]);
    printf("tables: ops give %d and %d\n", ops[0](21), ops[1](argc + 6));
    for (const struct node *n = &a; n; n = n->next) printf("tables: node %s\n", n->name);
    printf("tables: the addend bind is %ld bytes past __stderrp\n", (long)(*past_ref - (char *)&__stderrp));
    char buf[32];
    strcpy(buf, "guarded");
    strcat(buf, " buffer");
    printf("tables: [%s] %zu, isalpha %d, isdigit %d, toupper %c\n", buf, strlen(buf), !!isalpha('q'), !!isdigit('q'),
           toupper('q'));
    printf("tables: big frame %d\n", big_frame(3));
    atexit(bye);
    return 0;
}
