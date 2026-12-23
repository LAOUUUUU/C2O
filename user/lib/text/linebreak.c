/* c2o-text: line breaking, UAX #14 rules LB1 to LB31, default and
 * untailored. LB1 is already done in the tables.
 *
 * The text is read as units: a code point with the combining marks and ZWJs
 * that rule LB9 folds into it. A window of five units slides over it: z, a
 * | b, c, d, where | is the boundary being decided, z is all the lookback
 * needed, and c and d all the lookahead. Longer contexts (runs of spaces,
 * numbers, regional indicators) are kept as state. Each code point is
 * decoded at most twice (once more when it ends a run of marks), so the
 * whole pass is linear. */
#include "ucd.h"

void *memset(void *d, int c, size_t n); /* freestanding: no string.h */

/* Two classes of our own for the ends of the text. */
enum { SOT = TXT_LB_COUNT, EOT };

#define DOTTED_CIRCLE 0x25CC

struct unit {
    size_t start;    /* byte offset */
    uint32_t props;  /* of the first code point; 0 for a lone CM or ZWJ */
    uint8_t cls;     /* enum txt_lb, SOT or EOT */
    uint8_t dotted;  /* is U+25CC */
    uint8_t zwj_end; /* the last code point is ZWJ (LB8a) */
};

static struct unit read_unit(const char *text, size_t len, size_t *pos) {
    struct unit u = { *pos, 0, EOT, 0, 0 };
    if (*pos >= len)
        return u;
    uint32_t cp;
    size_t at = txt_utf8_next(text, len, *pos, &cp);
    u.props = txt_ucd_props(cp);
    u.cls = (uint8_t)txt_p_lb(u.props);
    u.dotted = cp == DOTTED_CIRCLE;
    u.zwj_end = u.cls == TXT_LB_ZWJ;

    /* LB9: marks and ZWJs join what is before them, except after these. */
    if (u.cls != TXT_LB_BK && u.cls != TXT_LB_CR && u.cls != TXT_LB_LF &&
        u.cls != TXT_LB_NL && u.cls != TXT_LB_SP && u.cls != TXT_LB_ZW) {
        while (at < len) {
            size_t next = txt_utf8_next(text, len, at, &cp);
            enum txt_lb c = txt_p_lb(txt_ucd_props(cp));
            if (c != TXT_LB_CM && c != TXT_LB_ZWJ)
                break;
            u.zwj_end = c == TXT_LB_ZWJ;
            at = next;
        }
    }
    /* LB10: a mark or ZWJ with nothing to join is like the letter A. */
    if (u.cls == TXT_LB_CM || u.cls == TXT_LB_ZWJ) {
        u.cls = TXT_LB_AL;
        u.props = 0;
    }
    *pos = at;
    return u;
}

#define IS(u, c)   ((u).cls == TXT_LB_##c)
#define EA(u)      (((u).props & TXT_P_EAST_ASIAN) != 0)
#define PI(u)      (((u).props & TXT_P_QU_PI) != 0)
#define PF(u)      (((u).props & TXT_P_QU_PF) != 0)
#define AKSARA(u)  (IS(u, AK) || IS(u, AS) || (u).dotted)

static int hard_or_space(struct unit u) { /* BK, CR, LF, NL, SP, ZW */
    return IS(u, BK) || IS(u, CR) || IS(u, LF) || IS(u, NL) || IS(u, SP) || IS(u, ZW);
}

/* What the rules remember from further back than z. */
struct state {
    uint8_t base;   /* class of the last unit that is not SP (LB8, 14, 16, 17) */
    uint8_t quote;  /* that unit is a quote that opens after LB15a */
    uint8_t number; /* LB25: 1 after NU (SY|IS)*, 2 after that and CL or CP */
    uint8_t ri_odd; /* LB30a: an odd run of RI ends at a */
};

/* Take `a`, which follows `z`, into the state. */
static void advance(struct state *s, struct unit z, struct unit a) {
    if (!IS(a, SP)) {
        s->base = a.cls;
        s->quote = IS(a, QU) && PI(a) &&
                   (z.cls == SOT || IS(z, OP) || IS(z, QU) || IS(z, GL) || hard_or_space(z));
    }
    if (IS(a, NU))
        s->number = 1;
    else if (s->number == 1 && (IS(a, SY) || IS(a, IS)))
        s->number = 1;
    else if (s->number == 1 && (IS(a, CL) || IS(a, CP)))
        s->number = 2;
    else
        s->number = 0;
    s->ri_odd = IS(a, RI) ? !s->ri_odd : 0;
}

/* The boundary between a and b. */
static enum txt_break decide(const struct state *s, struct unit z, struct unit a,
                             struct unit b, struct unit c, struct unit d) {
    const enum txt_break no = TXT_BREAK_NONE, may = TXT_BREAK_MAY, must = TXT_BREAK_MUST;

    if (IS(a, BK))                                                          /* LB4 */
        return must;
    if (IS(a, CR) && IS(b, LF))                                             /* LB5 */
        return no;
    if (IS(a, CR) || IS(a, LF) || IS(a, NL))
        return must;
    if (IS(b, BK) || IS(b, CR) || IS(b, LF) || IS(b, NL))                   /* LB6 */
        return no;
    if (IS(b, SP) || IS(b, ZW))                                             /* LB7 */
        return no;
    if (s->base == TXT_LB_ZW)                                               /* LB8 */
        return may;
    if (a.zwj_end)                                                          /* LB8a */
        return no;
    if (IS(a, WJ) || IS(b, WJ))                                             /* LB11 */
        return no;
    if (IS(a, GL))                                                          /* LB12 */
        return no;
    if (IS(b, GL) && !IS(a, SP) && !IS(a, HY) && !IS(a, HH))                /* LB12a */
        return no;
    if (IS(b, CL) || IS(b, CP) || IS(b, EX) || IS(b, SY))                   /* LB13 */
        return no;
    if (s->base == TXT_LB_OP)                                               /* LB14 */
        return no;
    if (s->quote)                                                           /* LB15a */
        return no;
    if (IS(b, QU) && PF(b) &&                                               /* LB15b */
        (c.cls == EOT || IS(c, GL) || IS(c, WJ) || IS(c, CL) || IS(c, QU) || IS(c, CP) ||
         IS(c, EX) || IS(c, IS) || IS(c, SY) || hard_or_space(c)))
        return no;
    if (IS(a, SP) && IS(b, IS) && IS(c, NU))                                /* LB15c */
        return may;
    if (IS(b, IS))                                                          /* LB15d */
        return no;
    if ((s->base == TXT_LB_CL || s->base == TXT_LB_CP) && IS(b, NS))        /* LB16 */
        return no;
    if (s->base == TXT_LB_B2 && IS(b, B2))                                  /* LB17 */
        return no;
    if (IS(a, SP))                                                          /* LB18 */
        return may;
    if ((IS(b, QU) && !PI(b)) || (IS(a, QU) && !PF(a)))                     /* LB19 */
        return no;
    /* LB19a. The ends of the text are not East Asian. */
    if (IS(b, QU) && (!EA(a) || !EA(c)))
        return no;
    if (IS(a, QU) && (!EA(b) || !EA(z)))
        return no;
    if (IS(a, CB) || IS(b, CB))                                             /* LB20 */
        return may;
    if ((IS(a, HY) || IS(a, HH)) && (IS(b, AL) || IS(b, HL)) &&             /* LB20a */
        (z.cls == SOT || IS(z, CB) || IS(z, GL) || hard_or_space(z)))
        return no;
    if (IS(b, BA) || IS(b, HH) || IS(b, HY) || IS(b, NS) || IS(a, BB))      /* LB21 */
        return no;
    if (IS(z, HL) && (IS(a, HY) || IS(a, HH)) && !IS(b, HL))                /* LB21a */
        return no;
    if (IS(a, SY) && IS(b, HL))                                             /* LB21b */
        return no;
    if (IS(b, IN))                                                          /* LB22 */
        return no;
    if (((IS(a, AL) || IS(a, HL)) && IS(b, NU)) ||                          /* LB23 */
        (IS(a, NU) && (IS(b, AL) || IS(b, HL))))
        return no;
    if ((IS(a, PR) && (IS(b, ID) || IS(b, EB) || IS(b, EM))) ||             /* LB23a */
        ((IS(a, ID) || IS(a, EB) || IS(a, EM)) && IS(b, PO)))
        return no;
    if (((IS(a, PR) || IS(a, PO)) && (IS(b, AL) || IS(b, HL))) ||           /* LB24 */
        ((IS(a, AL) || IS(a, HL)) && (IS(b, PR) || IS(b, PO))))
        return no;
    if (s->number && (IS(b, PO) || IS(b, PR)))                              /* LB25 */
        return no;
    if ((IS(a, PO) || IS(a, PR)) &&
        (IS(b, NU) || (IS(b, OP) && (IS(c, NU) || (IS(c, IS) && IS(d, NU))))))
        return no;
    if ((IS(a, HY) || IS(a, IS) || s->number == 1) && IS(b, NU))
        return no;
    if ((IS(a, JL) && (IS(b, JL) || IS(b, JV) || IS(b, H2) || IS(b, H3))) || /* LB26 */
        ((IS(a, JV) || IS(a, H2)) && (IS(b, JV) || IS(b, JT))) ||
        ((IS(a, JT) || IS(a, H3)) && IS(b, JT)))
        return no;
    if (((IS(a, JL) || IS(a, JV) || IS(a, JT) || IS(a, H2) || IS(a, H3)) && IS(b, PO)) || /* LB27 */
        (IS(a, PR) && (IS(b, JL) || IS(b, JV) || IS(b, JT) || IS(b, H2) || IS(b, H3))))
        return no;
    if ((IS(a, AL) || IS(a, HL)) && (IS(b, AL) || IS(b, HL)))               /* LB28 */
        return no;
    if ((IS(a, AP) && AKSARA(b)) ||                                         /* LB28a */
        (AKSARA(a) && (IS(b, VF) || IS(b, VI))) ||
        (AKSARA(z) && IS(a, VI) && (IS(b, AK) || b.dotted)) ||
        (AKSARA(a) && AKSARA(b) && IS(c, VF)))
        return no;
    if (IS(a, IS) && (IS(b, AL) || IS(b, HL)))                              /* LB29 */
        return no;
    if (((IS(a, AL) || IS(a, HL) || IS(a, NU)) && IS(b, OP) && !EA(b)) ||   /* LB30 */
        (IS(a, CP) && !EA(a) && (IS(b, AL) || IS(b, HL) || IS(b, NU))))
        return no;
    if (s->ri_odd && IS(b, RI))                                             /* LB30a */
        return no;
    if (IS(b, EM) && (IS(a, EB) || (a.props & TXT_P_PICT_CN)))              /* LB30b */
        return no;
    return may;                                                             /* LB31 */
}

void txt_linebreaks(const char *text, size_t len, uint8_t *brk) {
    memset(brk, TXT_BREAK_NONE, len);                                       /* LB2 */
    brk[len] = TXT_BREAK_MUST;                                              /* LB3 */
    if (len == 0)
        return;

    size_t pos = 0;
    struct unit z = { 0, 0, SOT, 0, 0 };
    struct unit a = read_unit(text, len, &pos);
    struct unit b = read_unit(text, len, &pos);
    struct unit c = read_unit(text, len, &pos);
    struct unit d = read_unit(text, len, &pos);
    struct state s = { SOT, 0, 0, 0 };
    advance(&s, z, a);

    while (b.cls != EOT) {
        brk[b.start] = (uint8_t)decide(&s, z, a, b, c, d);
        advance(&s, a, b);
        z = a;
        a = b;
        b = c;
        c = d;
        d = read_unit(text, len, &pos);
    }
}
