/* libSystem v0 host tests: ctype.c. On macOS every entry of the three
 * _DefaultRuneLocale tables and every function is compared with the host's
 * for a wide range of inputs (EOF and values above 255 included); on other
 * systems the C-locale definitions are checked for -1..255. Our own code.*/
#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "check.h"
#include "ls.h"

typedef struct { int nranges; void *ranges; } rr_t;
typedef struct {
    char magic[8], encoding[32];
    void *sgetrune, *sputrune;
    int32_t invalid_rune;
    uint32_t runetype[256];
    int32_t maplower[256], mapupper[256];
    rr_t a, b, c;
    void *variable;
    int variable_len, ncharclasses;
    void *charclasses;
} locale_t_;

extern const locale_t_ c2o__DefaultRuneLocale;
int c2o___maskrune(int, unsigned long);
int c2o___istype(int, unsigned long);
int c2o___isctype(int, unsigned long);
unsigned long c2o____runetype(int);
int c2o___toupper(int), c2o___tolower(int), c2o____toupper(int), c2o____tolower(int);
int c2o_isalnum(int), c2o_isalpha(int), c2o_isblank(int), c2o_iscntrl(int), c2o_isdigit(int), c2o_isgraph(int);
int c2o_islower(int), c2o_isprint(int), c2o_ispunct(int), c2o_isspace(int), c2o_isupper(int), c2o_isxdigit(int);
int c2o_isascii(int), c2o_toupper(int), c2o_tolower(int), c2o_digittoint(int);
int c2o_isnumber(int), c2o_ishexnumber(int), c2o_isideogram(int), c2o_isphonogram(int), c2o_isspecial(int), c2o_isrune(int);

#ifdef __APPLE__
extern int __maskrune(int, unsigned long);
extern int __toupper(int);
extern int __tolower(int);
#endif

static void layout(void) {
    const locale_t_ *l = &c2o__DefaultRuneLocale;
    CHECK(sizeof(locale_t_) == 3208);
    CHECK(offsetof(locale_t_, runetype) == 60 && offsetof(locale_t_, maplower) == 1084 && offsetof(locale_t_, mapupper) == 2108);
    CHECK(memcmp(l->magic, "RuneMagA", 8) == 0);
    CHECK_STR(l->encoding, "NONE");
    CHECK(l->invalid_rune == 0xfffd);
    CHECK(l->runetype['A'] == (0x40000u | 0x10000u | 0x8000u | 0x800u | 0x100u | 10u));
    CHECK(l->runetype['7'] == (0x40000u | 0x10000u | 0x800u | 0x400u | 7u));
    CHECK(l->runetype[' '] == (0x40000u | 0x20000u | 0x4000u));
    CHECK(l->runetype['\n'] == (0x4000u | 0x200u));
    CHECK(l->maplower['Q'] == 'q' && l->mapupper['q'] == 'Q' && l->maplower['q'] == 'q' && l->mapupper['1'] == '1');
}

#ifdef __APPLE__
static void apple_tables(void) {
    extern _RuneLocale _DefaultRuneLocale;
    const locale_t_ *l = &c2o__DefaultRuneLocale;
    CHECK(sizeof(_DefaultRuneLocale) == sizeof(locale_t_));
    CHECK(memcmp(l->magic, _DefaultRuneLocale.__magic, 8) == 0);
    CHECK(memcmp(l->encoding, _DefaultRuneLocale.__encoding, 32) == 0);
    CHECK(l->invalid_rune == _DefaultRuneLocale.__invalid_rune);
    for (int c = 0; c < 256; c++) {
        CHECK(l->runetype[c] == _DefaultRuneLocale.__runetype[c]);
        CHECK(l->maplower[c] == _DefaultRuneLocale.__maplower[c]);
        CHECK(l->mapupper[c] == _DefaultRuneLocale.__mapupper[c]);
    }
}
#endif

static int b(int x) { return !!x; }

/* Same answers as the host for one input. */
static void same(int c) {
    int lowc = c >= -1 && c <= 255;                 /* the range the C standard defines */
#ifdef __APPLE__
    int wide = 1;
#else
    int wide = 0;
#endif
    if (!lowc && !wide) return;
    CHECK(c2o_isalnum(c) == b((isalnum)(c)));
    CHECK(c2o_isalpha(c) == b((isalpha)(c)));
    CHECK(c2o_isblank(c) == b((isblank)(c)));
    CHECK(c2o_iscntrl(c) == b((iscntrl)(c)));
    CHECK(c2o_isdigit(c) == b((isdigit)(c)));
    CHECK(c2o_isgraph(c) == b((isgraph)(c)));
    CHECK(c2o_islower(c) == b((islower)(c)));
    CHECK(c2o_isprint(c) == b((isprint)(c)));
    CHECK(c2o_ispunct(c) == b((ispunct)(c)));
    CHECK(c2o_isspace(c) == b((isspace)(c)));
    CHECK(c2o_isupper(c) == b((isupper)(c)));
    CHECK(c2o_isxdigit(c) == b((isxdigit)(c)));
    CHECK(c2o_toupper(c) == (toupper)(c));
    CHECK(c2o_tolower(c) == (tolower)(c));
#ifdef __APPLE__
    CHECK(c2o_isascii(c) == b((isascii)(c)));
    CHECK(c2o_digittoint(c) == (digittoint)(c));
    CHECK(c2o_isnumber(c) == b((isnumber)(c)));
    CHECK(c2o_ishexnumber(c) == b((ishexnumber)(c)));
    CHECK(c2o_isideogram(c) == b((isideogram)(c)));
    CHECK(c2o_isphonogram(c) == b((isphonogram)(c)));
    CHECK(c2o_isspecial(c) == b((isspecial)(c)));
    CHECK(c2o_isrune(c) == b((isrune)(c)));
    CHECK(c2o___maskrune(c, 0xffffffffUL) == __maskrune(c, 0xffffffffUL));
    CHECK(c2o___maskrune(c, 0x1000) == __maskrune(c, 0x1000));
    CHECK(c2o___toupper(c) == __toupper(c) && c2o____toupper(c) == __toupper(c));
    CHECK(c2o___tolower(c) == __tolower(c) && c2o____tolower(c) == __tolower(c));
    CHECK(c2o___istype(c, 0x100) == b(__maskrune(c, 0x100)));
    CHECK(c2o___isctype(c, 0x100) == (c >= 0 && c < 256 ? b(__maskrune(c, 0x100)) : 0));
#endif
}

int main(void) {
    layout();
#ifdef __APPLE__
    apple_tables();
#endif
    for (int c = -1000; c <= 1000; c++) same(c);
    int big[] = { 0x1ffff, 0x10ffff, 0x110000, 0x7fffffff, (int)0x80000000, -0x7fffffff, 0x3b1, 0xe9, 0x100, -129, -256 };
    for (unsigned i = 0; i < sizeof big / sizeof *big; i++) same(big[i]);
    uint32_t x = 12345;
    for (int i = 0; i < 200000; i++) { x = x * 1664525u + 1013904223u; same((int)x >> (i % 24)); }
    /* the C-locale definitions, independent of the host */
    CHECK(c2o_isalpha('z') && !c2o_isalpha('0') && !c2o_isalpha(0xe9) && !c2o_isalpha(-1) && !c2o_isalpha(256));
    CHECK(c2o_isspace('\v') && c2o_isblank('\t') && !c2o_isblank('\n') && c2o_ispunct('~') && !c2o_ispunct(' '));
    CHECK(c2o_toupper('a') == 'A' && c2o_tolower('Z') == 'z' && c2o_toupper(-1) == -1 && c2o_toupper(300) == 300);
    CHECK(c2o_isascii(127) && !c2o_isascii(128) && !c2o_isascii(-1));
    CHECK(c2o_digittoint('7') == 7 && c2o_digittoint('c') == 12 && c2o_digittoint('g') == 0);
    CHECK(c2o_isxdigit('F') && !c2o_isxdigit('G') && c2o_iscntrl(127) && c2o_isprint(' ') && !c2o_isgraph(' '));
    CHECK(c2o___maskrune('A', 0x8000) == 0x8000 && c2o___maskrune(200, 0xffffffff) == 0 && c2o____runetype('A') == 0);
    CHECK_DONE("test_ls_ctype");
}
