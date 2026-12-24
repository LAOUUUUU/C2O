/* c2o-text: what GSUB, GPOS and GDEF share, and the plan (T3). Our own code,
 * from the OpenType specification's chapters on the common table formats and
 * on GDEF.
 *
 * The font is untrusted. A broken part of a layout table is left out: the
 * text is still shaped. Making a plan reads at most TXT_MAX_PLAN_WORK lookup
 * indices per table and keeps at most TXT_MAX_PLAN_LOOKUPS lookups. */
#include "internal.h"

#define TAG TXT_TAG

int32_t txt_coverage(txt_view *v, uint64_t at, uint32_t glyph) {
    uint32_t format = txt_r16(v, at), lo = 0, hi = txt_r16(v, at + 2);
    if (format != 1 && format != 2) return -1;
    while (lo < hi) { /* halves every step, so unsorted data can't loop */
        uint32_t mid = (lo + hi) / 2;
        if (format == 1) {
            uint32_t g = txt_r16(v, at + 4 + 2 * (uint64_t)mid);
            if (g == glyph) return (int32_t)mid;
            if (g < glyph) lo = mid + 1;
            else hi = mid;
        } else {
            uint64_t r = at + 4 + 6 * (uint64_t)mid;
            if (txt_r16(v, r + 2) < glyph) lo = mid + 1;
            else if (txt_r16(v, r) > glyph) hi = mid;
            else return (int32_t)(txt_r16(v, r + 4) + glyph - txt_r16(v, r));
        }
    }
    return -1;
}

uint32_t txt_class(txt_view *v, uint64_t at, uint32_t glyph) {
    if (!at) return 0; /* a NULL offset: every glyph is class 0 */
    uint32_t format = txt_r16(v, at);
    if (format == 1) {
        uint32_t first = txt_r16(v, at + 2), count = txt_r16(v, at + 4);
        return glyph >= first && glyph - first < count ? txt_r16(v, at + 6 + 2 * (uint64_t)(glyph - first)) : 0;
    }
    if (format != 2) return 0;
    uint32_t lo = 0, hi = txt_r16(v, at + 2);
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        uint64_t r = at + 4 + 6 * (uint64_t)mid;
        if (txt_r16(v, r + 2) < glyph) lo = mid + 1;
        else if (txt_r16(v, r) > glyph) hi = mid;
        else return txt_r16(v, r + 4);
    }
    return 0;
}

/* ---- the plan ---- */

/* The offset, from `base`, in the record with this tag; 0: none. count
 * records of a tag and an Offset16 start at `at`. */
static uint64_t find_tag(txt_view *v, uint64_t at, uint32_t count, uint32_t tag, uint64_t base) {
    for (uint32_t i = 0; i < count && !v->bad; i++) {
        uint64_t r = at + 6 * (uint64_t)i;
        if (txt_r32(v, r) != tag) continue;
        uint32_t off = txt_r16(v, r + 4);
        return off && !v->bad ? base + off : 0;
    }
    return 0;
}

/* Keeps the list in rising order of lookup; when it is full the highest
 * lookup is dropped. */
static void add_lookup(txt_plan_lookup *list, uint16_t *n, uint32_t lookup, uint32_t value) {
    uint32_t lo = 0, hi = *n;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (list[mid].lookup < lookup) lo = mid + 1;
        else hi = mid;
    }
    if (lo < *n && list[lo].lookup == lookup) {
        if (value > list[lo].value) list[lo].value = (uint16_t)value;
        return;
    }
    if (lo == TXT_MAX_PLAN_LOOKUPS) return;
    if (*n < TXT_MAX_PLAN_LOOKUPS) ++*n;
    for (uint32_t i = *n - 1u; i > lo; i--) list[i] = list[i - 1];
    list[lo] = (txt_plan_lookup){ (uint16_t)lookup, (uint16_t)value };
}

/* What a feature is set to: 0 off. */
static uint32_t setting(uint32_t tag, const txt_feature *features, size_t n) {
    static const uint32_t on[] = {
        TAG('c', 'c', 'm', 'p'), TAG('l', 'o', 'c', 'l'), TAG('r', 'l', 'i', 'g'), TAG('l', 'i', 'g', 'a'),
        TAG('c', 'a', 'l', 't'), TAG('c', 'l', 'i', 'g'), TAG('k', 'e', 'r', 'n'), TAG('m', 'a', 'r', 'k'),
        TAG('m', 'k', 'm', 'k'),
    };
    uint32_t value = 0;
    for (size_t i = 0; i < sizeof on / sizeof *on; i++)
        if (on[i] == tag) value = 1;
    for (size_t i = 0; i < n; i++)
        if (features[i].tag == tag) value = features[i].value;
    return value > 0xffff ? 0xffff : value;
}

/* The lookups of one of GSUB and GPOS. */
static void collect(const txt_font *f, txt_table table, uint32_t script, uint32_t language,
                    const txt_feature *features, size_t nfeatures, txt_plan_lookup *list, uint16_t *n) {
    txt_view v = { f->data + table.off, table.len, 0 };
    if (txt_r16(&v, 0) != 1) return;
    uint32_t scripts = txt_r16(&v, 4), feature_list = txt_r16(&v, 6), lookup_list = txt_r16(&v, 8);
    uint32_t lookups = txt_r16(&v, lookup_list), count = txt_r16(&v, feature_list);
    if (v.bad || !scripts || !feature_list || !lookup_list) return;

    uint32_t nscripts = txt_r16(&v, scripts);
    uint64_t at = find_tag(&v, scripts + 2u, nscripts, script, scripts);
    if (!at) at = find_tag(&v, scripts + 2u, nscripts, TAG('D', 'F', 'L', 'T'), scripts);
    if (!at) return;
    uint64_t lang = find_tag(&v, at + 4, txt_r16(&v, at + 2), language, at);
    if (!lang) {
        uint32_t off = txt_r16(&v, at);
        if (!off) return;
        lang = at + off;
    }
    uint32_t required = txt_r16(&v, lang + 2), nindex = txt_r16(&v, lang + 4), work = 0;
    if (v.bad) return;
    /* the required feature, then the others */
    for (uint32_t i = 0; i <= nindex && work < TXT_MAX_PLAN_WORK; i++, work++) {
        v.bad = 0;
        uint32_t index = i ? txt_r16(&v, lang + 6 + 2 * (uint64_t)(i - 1)) : required;
        if (v.bad) break;
        if (index >= count) continue;
        uint64_t record = feature_list + 2 + 6 * (uint64_t)index;
        uint32_t value = i ? setting(txt_r32(&v, record), features, nfeatures) : 1;
        uint64_t feature = feature_list + (uint64_t)txt_r16(&v, record + 4);
        uint32_t m = txt_r16(&v, feature + 2);
        if (v.bad || !value) continue;
        for (uint32_t k = 0; k < m && work < TXT_MAX_PLAN_WORK; k++, work++) {
            uint32_t lookup = txt_r16(&v, feature + 4 + 2 * (uint64_t)k);
            if (v.bad) break;
            if (lookup < lookups) add_lookup(list, n, lookup, value);
        }
    }
}

/* Where GDEF's parts are; 0: not there. */
static void open_gdef(txt_plan *p) {
    const txt_font *f = p->font;
    txt_view v = { f->data + f->gdef.off, f->gdef.len, 0 };
    if (txt_r16(&v, 0) != 1) return;
    uint32_t minor = txt_r16(&v, 2), classes = txt_r16(&v, 4), attach = txt_r16(&v, 10);
    if (v.bad) return;
    p->classes = classes < v.n ? classes : 0;
    p->attach_classes = attach < v.n ? attach : 0;
    if (minor >= 2) {
        uint32_t sets = txt_r16(&v, 12);
        p->mark_sets = sets < v.n ? sets : 0;
    }
    if (minor >= 3) {
        uint32_t store = txt_r32(&v, 14);
        p->store = !v.bad && store < v.n ? store : 0;
    }
}

int txt_plan_init(txt_plan *plan, const txt_font *f, const txt_instance *in, uint32_t script, uint32_t language,
                  txt_direction direction, const txt_feature *features, size_t nfeatures) {
    if (!plan) return TXT_EINVAL;
    __builtin_memset(plan, 0, sizeof *plan);
    if (!f || !f->data || (direction != TXT_LTR && direction != TXT_RTL) || (nfeatures && !features))
        return TXT_EINVAL;
    plan->font = f;
    plan->rtl = direction == TXT_RTL;
    if (in) plan->in = *in;
    plan->varied = (uint8_t)txt_var_active(f, in);
    open_gdef(plan);
    collect(f, f->gsub, script, language, features, nfeatures, plan->gsub, &plan->n_gsub);
    collect(f, f->gpos, script, language, features, nfeatures, plan->gpos, &plan->n_gpos);
    return TXT_OK;
}
