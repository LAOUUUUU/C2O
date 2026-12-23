/* c2o-text: the Unicode Bidirectional Algorithm, UAX #9 rules P1 to L2.
 *
 * Arrays are indexed by byte offset. A character's entry is that of its
 * first byte; the other bytes have the type BN, which every rule after X9
 * passes over, so they need no offset table.
 *
 * Time. Every step is one walk over the paragraph, or over each isolating
 * run sequence once (they do not overlap). No step searches for something:
 * - A sequence is walked by next(): the following byte that is not BN, or,
 *   from an isolate initiator, the matching PDI, which the X rules stored.
 * - Which strong types a bracket pair encloses is gathered on the BD16
 *   stack, not by reading the inside of each pair again. The type before the
 *   opening bracket is the last strong one of the walk. A closing bracket
 *   looks at most through the 63 entries of the stack.
 * - A run of ET or of neutrals is read twice: to find its end, to set it.
 * - L2 passes over the runs of a line once per level, at most 126 times.
 * The only fixed arrays are the two stacks, whose depths the annex limits. */
#include "bidi.h"

void *memset(void *d, int c, size_t n); /* freestanding: no string.h */

#define MAX_DEPTH 125
#define PAIRS 63
#define T(name) TXT_BIDI_##name
#define NEUTRAL_OVERRIDE T(ON) /* an override is T(L), T(R) or none */
#define SET(t) (1u << (t))
#define ISOLATE_INITIATORS (SET(T(LRI)) | SET(T(RLI)) | SET(T(FSI)))
#define REMOVED (SET(T(BN)) | SET(T(LRE)) | SET(T(RLE)) | SET(T(LRO)) | SET(T(RLO)) | SET(T(PDF)))
/* What W1 to I2 call NI. */
#define NEUTRALS (ISOLATE_INITIATORS | SET(T(PDI)) | SET(T(B)) | SET(T(S)) | SET(T(WS)) | SET(T(ON)))

/* Flags of a character. */
enum {
    F_NSM = 1,   /* its own class is NSM */
    F_INIT = 2,  /* an isolate initiator */
    F_CHAIN = 4, /* initiator: link is the matching PDI; PDI: has its initiator */
    F_PAIR = 8,  /* opening bracket with a pair: link is the closing one */
    F_HAS_L = 16, F_HAS_R = 32, /* strong types inside the pair */
    /* on an FSI, in the first pass */
    F_FSI_SEEN = F_HAS_L, F_FSI_RTL = F_HAS_R,
};

#define NONE UINT32_MAX

struct para {
    const char *text;
    size_t len;
    uint8_t *levels, *type, *flags;
    uint32_t *link;
    uint8_t base;
};

static enum txt_bidi class_at(const char *text, size_t len, size_t at, size_t *next) {
    uint32_t cp;
    *next = txt_utf8_next(text, len, at, &cp);
    return txt_p_bidi(txt_ucd_props(cp));
}

size_t txt_bidi_paragraph(const char *text, size_t len, size_t at) {
    while (at < len) {
        size_t next;
        if (class_at(text, len, at, &next) == T(B)) {
            if (text[at] == '\r' && next < len && text[next] == '\n')
                next++;
            return next;
        }
        at = next;
    }
    return len;
}

int txt_bidi_is_ltr(const char *text, size_t len, enum txt_dir dir) {
    if (dir == TXT_DIR_RTL)
        return 0;
    /* With none of these, no level can be odd: N1 and N0 give R only next
     * to R or AN, or next to EN that W7 did not make L, which needs a
     * strong R before it. An FSI then acts as LRI. */
    const uint32_t right = SET(T(R)) | SET(T(AL)) | SET(T(AN)) | SET(T(RLE)) |
                           SET(T(RLO)) | SET(T(RLI));
    for (size_t at = 0; at < len;) {
        if ((unsigned char)text[at] < 0x80) { /* ASCII has none of them */
            at++;
            continue;
        }
        if (right & SET(class_at(text, len, at, &at)))
            return 0;
    }
    return 1;
}

/* Classes, P2 and P3, and the direction of each FSI (X5c), in one pass. The
 * open isolates are a stack held in link[]. A strong character belongs to
 * the innermost one (those inside an isolate do not count outside it). */
static void classify(struct para *p, enum txt_dir dir) {
    uint32_t top = NONE;
    int base = dir == TXT_DIR_RTL ? 1 : dir == TXT_DIR_LTR ? 0 : -1;
    memset(p->flags, 0, p->len);
    memset(p->type, T(BN), p->len);
    for (size_t at = 0, next; at < p->len; at = next) {
        enum txt_bidi c = class_at(p->text, p->len, at, &next);
        p->type[at] = (uint8_t)c;
        if (c == T(L) || c == T(R) || c == T(AL)) {
            if (top == NONE) {
                if (base < 0)
                    base = c != T(L);
            } else if (p->type[top] == T(FSI) && !(p->flags[top] & F_FSI_SEEN)) {
                p->flags[top] |= c == T(L) ? F_FSI_SEEN : F_FSI_SEEN | F_FSI_RTL;
            }
        } else if (ISOLATE_INITIATORS & SET(c)) {
            p->link[at] = top;
            top = (uint32_t)at;
        } else if (c == T(PDI) && top != NONE) {
            top = p->link[top];
        } else if (c == T(NSM)) {
            p->flags[at] = F_NSM;
        }
    }
    p->base = base > 0;
}

struct status {
    uint32_t initiator;
    uint8_t level, override, isolate;
};

/* X1 to X8: the embedding level of every character, and what overrides do
 * to types. The removed controls become BN (X9). */
static void explicit_levels(struct para *p) {
    struct status stack[MAX_DEPTH + 2]; /* levels rise strictly, from 0 */
    unsigned depth = 1, over_isolates = 0, over_embeddings = 0, isolates = 0;
    stack[0] = (struct status){ NONE, p->base, NEUTRAL_OVERRIDE, 0 };
    for (size_t at = 0, next; at < p->len; at = next) {
        next = at + 1;
        enum txt_bidi c = (enum txt_bidi)p->type[at];
        if (c == T(BN))
            continue;
        if (c == T(B)) {
            p->levels[at] = p->base;
            continue;
        }
        if (c == T(PDF)) {
            if (!over_isolates) {
                if (over_embeddings)
                    over_embeddings--;
                else if (!stack[depth - 1].isolate && depth > 1)
                    depth--;
            }
            p->type[at] = T(BN);
            continue;
        }
        if (c == T(PDI)) {
            if (over_isolates) {
                over_isolates--;
            } else if (isolates) {
                over_embeddings = 0;
                while (!stack[depth - 1].isolate)
                    depth--;
                uint32_t open = stack[--depth].initiator;
                isolates--;
                p->link[open] = (uint32_t)at;
                p->flags[open] |= F_CHAIN;
                p->flags[at] |= F_CHAIN;
            }
        }
        const struct status *now = &stack[depth - 1];
        int embed = c == T(LRE) || c == T(RLE) || c == T(LRO) || c == T(RLO);
        if (!embed) {
            p->levels[at] = now->level;
            if (now->override != NEUTRAL_OVERRIDE)
                p->type[at] = now->override;
        }
        if (!embed && !(ISOLATE_INITIATORS & SET(c)))
            continue;

        /* X2 to X5c: a new level, unless it would be too deep. */
        int rtl = c == T(RLE) || c == T(RLO) || c == T(RLI) ||
                  (c == T(FSI) && (p->flags[at] & F_FSI_RTL));
        unsigned level = rtl ? (now->level + 1u) | 1u : (now->level + 2u) & ~1u;
        if (embed)
            p->type[at] = T(BN);
        else
            p->flags[at] |= F_INIT;
        if (level <= MAX_DEPTH && !over_isolates && !over_embeddings) {
            uint8_t override = c == T(LRO) ? T(L) : c == T(RLO) ? T(R) : NEUTRAL_OVERRIDE;
            stack[depth++] = (struct status){ (uint32_t)at, (uint8_t)level, override, !embed };
            isolates += !embed;
        } else if (!embed) {
            over_isolates++;
        } else if (!over_isolates) {
            over_embeddings++;
        }
    }
}

/* The next character that X9 keeps. */
static size_t kept(const struct para *p, size_t at) {
    while (at < p->len && p->type[at] == T(BN))
        at++;
    return at;
}

/* The character after `at` in its isolating run sequence, or len (BD13).
 * A character's type never becomes or stops being BN after X9. */
static size_t next_in(const struct para *p, size_t at) {
    if ((p->flags[at] & (F_INIT | F_CHAIN)) == (F_INIT | F_CHAIN))
        return p->link[at];
    size_t j = kept(p, at + 1);
    return j < p->len && p->levels[j] == p->levels[at] ? j : p->len;
}

/* One isolating run sequence; sos, eos and e are T(L) or T(R). */
struct seq {
    size_t first;
    uint8_t sos, eos, e;
};

/* W1, W2 and W3.
 *
 * W1 gives a mark ON after an isolate initiator or PDI. Here it takes their
 * type like any other: that is a neutral, or under an override the
 * embedding direction, and N1 and N2 give either the same as ON. */
static void weak_marks(struct para *p, const struct seq *s) {
    unsigned prev = s->sos, strong = s->sos;
    for (size_t at = s->first; at < p->len; at = next_in(p, at)) {
        unsigned t = p->type[at];
        if (t == T(NSM))
            t = prev;
        prev = t;
        if (t == T(L) || t == T(R) || t == T(AL))
            strong = t;
        else if (t == T(EN) && strong == T(AL))
            t = T(AN);
        p->type[at] = (uint8_t)(t == T(AL) ? T(R) : t);
    }
}

/* W4: a single separator between two numbers. */
static void separators(struct para *p, const struct seq *s) {
    unsigned prev = s->sos;
    for (size_t at = s->first, next; at < p->len; at = next) {
        next = next_in(p, at);
        unsigned t = p->type[at], after = next < p->len ? p->type[next] : s->eos;
        if (prev == after && ((t == T(ES) && prev == T(EN)) ||
                              (t == T(CS) && (prev == T(EN) || prev == T(AN)))))
            p->type[at] = (uint8_t)prev;
        prev = t;
    }
}

/* W5, W6 and W7. */
static void terminators(struct para *p, const struct seq *s) {
    unsigned prev = s->sos, strong = s->sos;
    for (size_t at = s->first; at < p->len;) {
        unsigned t = p->type[at];
        size_t end = next_in(p, at);
        if (t == T(ET)) {
            while (end < p->len && p->type[end] == T(ET))
                end = next_in(p, end);
            unsigned after = end < p->len ? p->type[end] : s->eos;
            t = prev == T(EN) || after == T(EN) ? T(EN) : T(ON);
        } else if (t == T(ES) || t == T(CS)) {
            t = T(ON);
        }
        prev = t; /* before W7: an ET after EN is a number too */
        if (t == T(L) || t == T(R))
            strong = t;
        else if (t == T(EN) && strong == T(L))
            t = T(L);
        for (; at != end; at = next_in(p, at))
            p->type[at] = (uint8_t)t;
    }
}

/* The strong direction of a type for N0 to N2: T(L), T(R) (EN and AN count
 * as R), or T(ON) for none. */
static unsigned direction(unsigned t) {
    if (t == T(L))
        return T(L);
    if (t == T(R) || t == T(EN) || t == T(AN))
        return T(R);
    return T(ON);
}

/* BD16. Returns 0 if the 63-entry stack overflowed: then the sequence has
 * no pairs. The strong types inside a pair are gathered in the flags of its
 * opening bracket. */
static int find_pairs(struct para *p, const struct seq *s) {
    struct { uint32_t close, open; uint8_t has; } stack[PAIRS];
    unsigned depth = 0;
    for (size_t at = s->first; at < p->len; at = next_in(p, at)) {
        if (p->type[at] != T(ON)) {
            unsigned d = direction(p->type[at]);
            if (depth && d != T(ON))
                stack[depth - 1].has |= d == T(L) ? F_HAS_L : F_HAS_R;
            continue;
        }
        uint32_t cp;
        enum txt_bracket_type kind;
        txt_utf8_next(p->text, p->len, at, &cp);
        uint32_t other = txt_bracket(cp, &kind);
        /* U+3008 and U+3009 are canonically U+2329 and U+232A */
        if (cp == 0x3009)
            cp = 0x232A;
        if (other == 0x3009)
            other = 0x232A;
        if (kind == TXT_BRACKET_OPEN) {
            if (depth == PAIRS)
                return 0;
            stack[depth].close = other;
            stack[depth].open = (uint32_t)at;
            stack[depth++].has = 0;
        } else if (kind == TXT_BRACKET_CLOSE) {
            unsigned k = depth;
            uint8_t has = 0;
            while (k && stack[k - 1].close != cp)
                k--;
            if (!k)
                continue;
            while (depth >= k)
                has |= stack[--depth].has;
            p->link[stack[depth].open] = (uint32_t)at;
            p->flags[stack[depth].open] |= F_PAIR | has;
            if (depth)
                stack[depth - 1].has |= has;
        }
    }
    return 1;
}

/* Give a bracket its direction, and the marks that follow it (N0). */
static void set_bracket(struct para *p, size_t at, unsigned d) {
    p->type[at] = (uint8_t)d;
    for (at = next_in(p, at); at < p->len && (p->flags[at] & F_NSM); at = next_in(p, at))
        p->type[at] = (uint8_t)d;
}

/* N0, pairs in the order of their opening brackets. */
static void brackets(struct para *p, const struct seq *s) {
    if (!find_pairs(p, s))
        return;
    unsigned strong = s->sos;
    unsigned same = s->e == T(L) ? F_HAS_L : F_HAS_R;
    for (size_t at = s->first; at < p->len; at = next_in(p, at)) {
        unsigned f = p->flags[at];
        if ((f & F_PAIR) && (f & (F_HAS_L | F_HAS_R))) {
            /* The embedding direction if it is inside. Else only the other
             * one is, and the last strong type before the pair says which
             * to take. */
            unsigned d = (f & same) ? s->e : strong;
            set_bracket(p, at, d);
            set_bracket(p, p->link[at], d);
        }
        unsigned d = direction(p->type[at]);
        if (d != T(ON))
            strong = d;
    }
}

/* N1 and N2. */
static void neutrals(struct para *p, const struct seq *s) {
    unsigned prev = s->sos;
    for (size_t at = s->first; at < p->len;) {
        if (!(NEUTRALS & SET(p->type[at]))) {
            prev = direction(p->type[at]);
            at = next_in(p, at);
            continue;
        }
        size_t end = at;
        while (end < p->len && (NEUTRALS & SET(p->type[end])))
            end = next_in(p, end);
        unsigned after = end < p->len ? direction(p->type[end]) : s->eos;
        unsigned d = prev == after ? prev : s->e;
        for (; at != end; at = next_in(p, at))
            p->type[at] = (uint8_t)d;
    }
}

/* X10: every isolating run sequence, then W1 to N2 on it. */
static void sequences(struct para *p) {
    unsigned before = p->base;
    int any = 0;
    for (size_t i = kept(p, 0); i < p->len; i = kept(p, i + 1)) {
        unsigned level = p->levels[i];
        int starts = (!any || level != before) &&
                     (p->flags[i] & (F_INIT | F_CHAIN)) != F_CHAIN; /* a matched PDI */
        unsigned high = level > before ? level : before;
        any = 1;
        before = level;
        if (!starts)
            continue;
        struct seq s = { i, (high & 1) ? T(R) : T(L), 0, (level & 1) ? T(R) : T(L) };
        size_t last = i;
        for (size_t j = next_in(p, i); j < p->len; j = next_in(p, j))
            last = j;
        unsigned after = p->base;
        if (!(p->flags[last] & F_INIT)) {
            size_t j = kept(p, last + 1);
            if (j < p->len)
                after = p->levels[j];
        }
        s.eos = ((after > level ? after : level) & 1) ? T(R) : T(L);
        weak_marks(p, &s);
        separators(p, &s);
        terminators(p, &s);
        brackets(p, &s);
        neutrals(p, &s);
    }
}

/* I1 and I2; removed characters and later bytes take the level before. */
static void implicit_levels(struct para *p) {
    uint8_t before = p->base;
    for (size_t at = 0; at < p->len; at++) {
        unsigned t = p->type[at], level = p->levels[at];
        if (t != T(BN)) {
            if (level & 1)
                level += t != T(R);
            else
                level += t == T(R) ? 1 : t == T(L) ? 0 : 2;
            before = (uint8_t)level;
        }
        p->levels[at] = before;
    }
}

int txt_bidi_levels(const char *text, size_t len, enum txt_dir dir,
                    uint8_t *levels, uint32_t *work) {
    if (len > TXT_BIDI_MAX_LEN)
        return -1;
    struct para p;
    p.text = text;
    p.len = len;
    p.levels = levels;
    p.link = work;
    p.type = (uint8_t *)(work + len);
    p.flags = p.type + len;
    classify(&p, dir);
    explicit_levels(&p);
    sequences(&p);
    implicit_levels(&p);
    return p.base;
}

/* ---- one line --------------------------------------------------------- */

struct builder {
    struct txt_bidi_run *runs; /* NULL: only count */
    size_t n;
    uint8_t level;
};

/* Append [from, to) at `level` to the runs, in logical order. */
static void append(struct builder *b, size_t from, size_t to, uint8_t level) {
    if (from == to)
        return;
    if (!b->n || b->level != level) {
        if (b->runs)
            b->runs[b->n] = (struct txt_bidi_run){ (uint32_t)from, (uint32_t)to, level };
        b->n++;
        b->level = level;
    } else if (b->runs) {
        b->runs[b->n - 1].end = (uint32_t)to;
    }
}

static void append_levels(struct builder *b, const uint8_t *levels, size_t from, size_t to) {
    while (from < to) {
        size_t end = from + 1;
        while (end < to && levels[end] == levels[from])
            end++;
        append(b, from, end, levels[from]);
        from = end;
    }
}

/* The logical runs of the line with L1 applied. */
static size_t logical_runs(const char *text, int base, const uint8_t *levels,
                           size_t from, size_t to, struct txt_bidi_run *runs) {
    const uint32_t space = SET(T(WS)) | ISOLATE_INITIATORS | SET(T(PDI)) | REMOVED;
    struct builder b = { runs, 0, 0 };
    size_t done = from; /* what follows is white space not yet placed */
    for (size_t at = from, next; at < to; at = next) {
        enum txt_bidi c = class_at(text, to, at, &next);
        if (c == T(S) || c == T(B)) {
            append(&b, done, next, (uint8_t)base);
            done = next;
        } else if (!(space & SET(c))) {
            append_levels(&b, levels, done, next);
            done = next;
        }
    }
    append(&b, done, to, (uint8_t)base);
    return b.n;
}

/* L2: from the highest level down to the lowest odd one, reverse every
 * stretch of runs at that level or higher. */
static void reorder(struct txt_bidi_run *runs, size_t n) {
    unsigned high = 0, low = MAX_DEPTH + 2;
    for (size_t i = 0; i < n; i++) {
        unsigned level = runs[i].level;
        if (level > high)
            high = level;
        if ((level & 1) && level < low)
            low = level;
    }
    for (unsigned level = high; level >= low; level--) {
        for (size_t i = 0; i < n; i++) {
            if (runs[i].level < level)
                continue;
            size_t j = i;
            while (j < n && runs[j].level >= level)
                j++;
            for (size_t a = i, z = j - 1; a < z; a++, z--) {
                struct txt_bidi_run swap = runs[a];
                runs[a] = runs[z];
                runs[z] = swap;
            }
            i = j - 1;
        }
    }
}

size_t txt_bidi_line(const char *text, size_t len, int base, const uint8_t *levels,
                     size_t from, size_t to, struct txt_bidi_run *runs, size_t room) {
    if (to > len)
        to = len;
    if (from >= to)
        return 0;
    size_t n = logical_runs(text, base, levels, from, to, NULL);
    if (n <= room) {
        logical_runs(text, base, levels, from, to, runs);
        reorder(runs, n);
    }
    return n;
}
