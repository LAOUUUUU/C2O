/* c2o-text: extended grapheme clusters, UAX #29 rules GB1 to GB999.
 *
 * Every rule that looks back further than one code point (GB9c, GB11, GB12
 * and GB13) is kept as a small state, so nothing is read twice. All that
 * state starts inside a cluster (no boundary can fall between the parts of
 * such a sequence, and regional indicators break only after a whole pair),
 * so starting at any boundary gives the same answer. */
#include "ucd.h"

size_t txt_next_grapheme(const char *text, size_t len, size_t at) {
    if (at >= len)
        return len;
    uint32_t cp;
    size_t pos = txt_utf8_next(text, len, at, &cp);
    uint32_t p = txt_ucd_props(cp);
    int ri_odd = 0; /* GB12, GB13: an odd run of regional indicators */
    int pict = 0;   /* GB11: 1 after ExtPict Extend*, 2 after that and ZWJ */
    int linker = 0; /* GB9c: after InCB=Linker InCB=Extend* */

    while (pos < len) {
        enum txt_gcb a = txt_p_gcb(p);

        if (a == TXT_GCB_RI)
            ri_odd = !ri_odd;
        else
            ri_odd = 0;

        if (p & TXT_P_EXTPICT)
            pict = 1;
        else if (pict == 1 && a == TXT_GCB_ZWJ)
            pict = 2;
        else if (!(pict == 1 && a == TXT_GCB_EXTEND))
            pict = 0;

        if (txt_p_incb(p) == TXT_INCB_LINKER)
            linker = 1;
        else if (txt_p_incb(p) != TXT_INCB_EXTEND)
            linker = 0;

        size_t next = txt_utf8_next(text, len, pos, &cp);
        p = txt_ucd_props(cp);
        enum txt_gcb b = txt_p_gcb(p);

        int join;
        if (a == TXT_GCB_CR && b == TXT_GCB_LF)                                      /* GB3 */
            join = 1;
        else if (a == TXT_GCB_CONTROL || a == TXT_GCB_CR || a == TXT_GCB_LF)         /* GB4 */
            join = 0;
        else if (b == TXT_GCB_CONTROL || b == TXT_GCB_CR || b == TXT_GCB_LF)         /* GB5 */
            join = 0;
        else if (a == TXT_GCB_L && (b == TXT_GCB_L || b == TXT_GCB_V ||
                                    b == TXT_GCB_LV || b == TXT_GCB_LVT))            /* GB6 */
            join = 1;
        else if ((a == TXT_GCB_LV || a == TXT_GCB_V) && (b == TXT_GCB_V || b == TXT_GCB_T)) /* GB7 */
            join = 1;
        else if ((a == TXT_GCB_LVT || a == TXT_GCB_T) && b == TXT_GCB_T)             /* GB8 */
            join = 1;
        else if (b == TXT_GCB_EXTEND || b == TXT_GCB_ZWJ)                            /* GB9 */
            join = 1;
        else if (b == TXT_GCB_SPACINGMARK || a == TXT_GCB_PREPEND)                   /* GB9a, GB9b */
            join = 1;
        else if (linker && txt_p_incb(p) == TXT_INCB_CONSONANT)                      /* GB9c */
            join = 1;
        else if (pict == 2 && (p & TXT_P_EXTPICT))                                   /* GB11 */
            join = 1;
        else                                                                         /* GB12, GB13, GB999 */
            join = ri_odd && b == TXT_GCB_RI;

        if (!join)
            break;
        pos = next;
    }
    return pos;
}
