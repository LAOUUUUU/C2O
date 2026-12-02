/* W2: a program whose imports pull in a diamond of DLLs (a -> b, c -> d),
 * a DLL with static TLS, an ordinal-only import and a data import. ntdll
 * must attach them dependencies first (d, b, c, a, then tls) with
 * lpReserved != NULL, bind every slot, give the program and w2tls their
 * own TLS blocks, list them all in PEB_LDR_DATA, and detach them in
 * reverse order when main returns. Our own code. */
#include "w2lib.h"
__declspec(dllimport) int a_value(void);
__declspec(dllimport) int d_value(void);
__declspec(dllimport) int d_ord(void);          /* by ordinal (@5 NONAME) */
__declspec(dllimport) extern int d_counter;     /* data */
__declspec(dllimport) int t_get(void);

__declspec(thread) int e_tls = 11;

struct list { struct list *next, *prev; };

int main(void) {
    struct w2_line l = { .n = 0 };
    int a = a_value(), t = t_get(), t2 = t_get();
    w2_add(&l, "win: load a="); w2_num(&l, (uint64_t)a);
    w2_add(&l, " ord="); w2_num(&l, (uint64_t)d_ord());
    w2_add(&l, " counter="); w2_num(&l, (uint64_t)d_counter);
    w2_add(&l, " tls="); w2_num(&l, (uint64_t)t); w2_add(&l, ","); w2_num(&l, (uint64_t)t2);
    w2_add(&l, " etls="); w2_num(&l, (uint64_t)e_tls);
    w2_emit(&l);
    /* PEB_LDR_DATA: the in-memory-order list at +0x20 (winternl.h); each
     * link sits at +0x10 in its entry, BaseDllName at +0x58. */
    uint8_t *ldr = (uint8_t *)(uintptr_t)w2_peb()->ldr;
    struct list *head = (struct list *)(ldr + 0x20);
    struct w2_line m = { .n = 0 };
    w2_add(&m, "win: modules");
    int n = 0;
    for (struct list *e = head->next; e != head && n < 20; e = e->next, n++) {
        struct nt_unicode_string *bn = (struct nt_unicode_string *)((uint8_t *)e - 0x10 + 0x58);
        const uint16_t *s = (const uint16_t *)(uintptr_t)bn->buffer;
        char c[64];
        unsigned k = 0;
        for (; k < bn->length / 2 && k < 63; k++) c[k] = (char)s[k];
        c[k] = 0;
        w2_add(&m, " "); w2_add(&m, c);
    }
    w2_emit(&m);
    int ok = a == 38 && d_ord() == 5 && d_counter == 40 && t == 77 && t2 == 78 && e_tls == 11 && d_value() == 4;
    w2_say(ok ? "win: load ok" : "win: load FAIL", 0, 0);
    return ok ? 0 : 1;
}
