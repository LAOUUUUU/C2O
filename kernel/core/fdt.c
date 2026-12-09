/* Flattened device tree reader. Our own code, written from the
 * Devicetree Specification v0.4, chapter 5 (header, structure block tokens,
 * strings block). See fdt.h. */
#include "fdt.h"

#define FDT_MAGIC      0xd00dfeedu
#define FDT_BEGIN_NODE 1u
#define FDT_END_NODE   2u
#define FDT_PROP       3u
#define FDT_NOP        4u
#define FDT_END        9u
#define MAX_DEPTH      32

uint32_t fdt_be32(const void *p) {
    const uint8_t *b = p;
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* Length of a NUL-terminated string starting at p, which must end before
 * limit; -1 if there is no NUL in range. */
static long bounded_len(const uint8_t *p, const uint8_t *limit) {
    for (const uint8_t *q = p; q < limit; q++)
        if (!*q) return q - p;
    return -1;
}

uint32_t fdt_total_size(const void *blob) {
    if (fdt_be32(blob) != FDT_MAGIC) return 0;
    return fdt_be32((const uint8_t *)blob + 4);
}

int fdt_open(struct fdt *f, const void *blob, size_t max_len) {
    const uint8_t *b = blob;
    if (max_len < 40 || fdt_be32(b) != FDT_MAGIC) return -1;
    uint32_t total = fdt_be32(b + 4);
    if (total < 40 || total > max_len) return -2;
    uint32_t version = fdt_be32(b + 20), last_comp = fdt_be32(b + 24);
    if (version < 17 || last_comp > 17) return -3;   /* v17 adds size_dt_struct */
    uint64_t os = fdt_be32(b + 8), ostr = fdt_be32(b + 12);
    uint64_t sstr = fdt_be32(b + 32), ss = fdt_be32(b + 36);
    uint64_t orsv = fdt_be32(b + 16);
    if (os % 4 || os + ss > total || ostr + sstr > total) return -4;
    if (orsv < 40 || orsv % 8 || orsv + 16 > total) return -4;
    f->blob = b;
    f->size = total;
    f->off_struct = (uint32_t)os;
    f->size_struct = (uint32_t)ss;
    f->off_strings = (uint32_t)ostr;
    f->size_strings = (uint32_t)sstr;
    f->off_rsvmap = (uint32_t)orsv;
    return 0;
}

static const uint8_t *sb(const struct fdt *f) { return f->blob + f->off_struct; }

static int rd32(const struct fdt *f, uint32_t pos, uint32_t *v) {
    if ((uint64_t)pos + 4 > f->size_struct) return -1;
    *v = fdt_be32(sb(f) + pos);
    return 0;
}

/* Read the token at *pos and move *pos to the next one. */
static int step(const struct fdt *f, uint32_t *pos, uint32_t *tok) {
    if (rd32(f, *pos, tok)) return -1;
    uint64_t next = (uint64_t)*pos + 4;
    switch (*tok) {
    case FDT_BEGIN_NODE: {
        long n = bounded_len(sb(f) + next, sb(f) + f->size_struct);
        if (n < 0) return -1;
        next += ((uint64_t)n + 1 + 3) & ~3ull;
        break;
    }
    case FDT_PROP: {
        uint32_t len;
        if (rd32(f, *pos + 4, &len)) return -1;
        next += 8 + (((uint64_t)len + 3) & ~3ull);
        break;
    }
    case FDT_END_NODE: case FDT_NOP: break;
    case FDT_END: return 0;
    default: return -1;
    }
    if (next > f->size_struct) return -1;
    *pos = (uint32_t)next;
    return 0;
}

static int is_node(const struct fdt *f, int node) {
    uint32_t tok;
    return node >= 0 && !rd32(f, (uint32_t)node, &tok) && tok == FDT_BEGIN_NODE;
}

const char *fdt_node_name(const struct fdt *f, int node) {
    if (!is_node(f, node)) return 0;
    const char *name = (const char *)sb(f) + node + 4;
    if (bounded_len((const uint8_t *)name, sb(f) + f->size_struct) < 0) return 0;
    return name;
}

const void *fdt_prop(const struct fdt *f, int node, const char *name, uint32_t *len) {
    if (!is_node(f, node)) return 0;
    uint32_t pos = (uint32_t)node, tok;
    if (step(f, &pos, &tok)) return 0;
    for (uint32_t guard = 0; guard < f->size_struct; guard++) {
        uint32_t at = pos;
        if (step(f, &pos, &tok)) return 0;
        if (tok == FDT_NOP) continue;
        if (tok != FDT_PROP) return 0;   /* properties come before children */
        uint32_t plen, nameoff;
        rd32(f, at + 4, &plen);
        rd32(f, at + 8, &nameoff);
        if (nameoff >= f->size_strings) return 0;
        const uint8_t *strs = f->blob + f->off_strings;
        if (bounded_len(strs + nameoff, strs + f->size_strings) < 0) return 0;
        if (str_eq((const char *)strs + nameoff, name)) {
            if (len) *len = plen;
            return sb(f) + at + 12;
        }
    }
    return 0;
}

int fdt_is_compatible(const struct fdt *f, int node, const char *compat) {
    uint32_t len;
    const char *list = fdt_prop(f, node, "compatible", &len);
    if (!list) return 0;
    uint32_t i = 0;
    while (i < len) {
        long n = bounded_len((const uint8_t *)list + i, (const uint8_t *)list + len);
        if (n < 0) return 0;
        if (str_eq(list + i, compat)) return 1;
        i += (uint32_t)n + 1;
    }
    return 0;
}

int fdt_find_compatible(const struct fdt *f, const char *compat, int start) {
    uint32_t pos = 0, tok;
    for (uint32_t guard = 0; guard < f->size_struct; guard++) {
        uint32_t at = pos;
        if (step(f, &pos, &tok) || tok == FDT_END) return -1;
        if (tok == FDT_BEGIN_NODE && (int)at > start && fdt_is_compatible(f, (int)at, compat))
            return (int)at;
    }
    return -1;
}

int fdt_parent(const struct fdt *f, int node) {
    int stack[MAX_DEPTH];
    int depth = 0;
    uint32_t pos = 0, tok;
    for (uint32_t guard = 0; guard < f->size_struct; guard++) {
        uint32_t at = pos;
        if (step(f, &pos, &tok) || tok == FDT_END) return -1;
        if (tok == FDT_BEGIN_NODE) {
            if ((int)at == node) return depth ? stack[depth - 1] : -1;
            if (depth == MAX_DEPTH) return -1;
            stack[depth++] = (int)at;
        } else if (tok == FDT_END_NODE) {
            if (!depth) return -1;
            depth--;
        }
    }
    return -1;
}

/* Does node name "memory@40000000" match path component "memory" (len n)? */
static int name_matches(const char *name, const char *comp, long n) {
    int comp_has_unit = 0;
    long i = 0;
    for (; i < n; i++) {
        if (name[i] != comp[i]) return 0;
        if (comp[i] == '@') comp_has_unit = 1;
    }
    return name[i] == '\0' || (name[i] == '@' && !comp_has_unit);
}

static int find_child(const struct fdt *f, int node, const char *comp, long n) {
    uint32_t pos = (uint32_t)node, tok;
    int depth = 0;
    if (step(f, &pos, &tok)) return -1;
    for (uint32_t guard = 0; guard < f->size_struct; guard++) {
        uint32_t at = pos;
        if (step(f, &pos, &tok) || tok == FDT_END) return -1;
        if (tok == FDT_BEGIN_NODE) {
            if (depth == 0) {
                const char *name = fdt_node_name(f, (int)at);
                if (name && name_matches(name, comp, n)) return (int)at;
            }
            depth++;
        } else if (tok == FDT_END_NODE) {
            if (depth == 0) return -1;
            depth--;
        }
    }
    return -1;
}

int fdt_find_path(const struct fdt *f, const char *path) {
    uint32_t pos = 0, tok;
    int node = -1;
    for (uint32_t guard = 0; guard < f->size_struct && node < 0; guard++) {
        uint32_t at = pos;
        if (step(f, &pos, &tok) || tok == FDT_END) return -1;
        if (tok == FDT_BEGIN_NODE) node = (int)at;
        else if (tok != FDT_NOP) return -1;
    }
    if (node < 0 || path[0] != '/') return -1;
    const char *p = path + 1;
    while (*p) {
        long n = 0;
        while (p[n] && p[n] != '/') n++;
        if (n) {
            node = find_child(f, node, p, n);
            if (node < 0) return -1;
        }
        p += n;
        if (*p == '/') p++;
    }
    return node;
}

static uint32_t cells(const struct fdt *f, int node, const char *name, uint32_t dflt) {
    uint32_t len;
    const uint8_t *v = fdt_prop(f, node, name, &len);
    return v && len == 4 ? fdt_be32(v) : dflt;
}

/* Read n (at most 2) big-endian cells. */
static uint64_t read_cells(const uint8_t *p, uint32_t n) {
    uint64_t v = 0;
    for (uint32_t i = 0; i < n; i++) v = v << 32 | fdt_be32(p + 4 * i);
    return v;
}

/* Move [*a, *a + size) from bus's address space into its parent's through
 * bus's "ranges" (Devicetree spec v0.4, 2.3.8): entries of (child address
 * in bus's #address-cells, parent address in the parent's #address-cells,
 * length in bus's #size-cells). The region must fit inside one entry.
 * 0 on success, -1 if bus has no "ranges", a damaged one, or no window. */
static int translate(const struct fdt *f, int bus, int parent, uint64_t *a, uint64_t size) {
    uint32_t len;
    const uint8_t *r = fdt_prop(f, bus, "ranges", &len);
    if (!r) return -1;                               /* not reachable from the CPU */
    if (len == 0) return 0;                          /* identity */
    uint32_t cac = cells(f, bus, "#address-cells", 2), csc = cells(f, bus, "#size-cells", 1);
    uint32_t pac = cells(f, parent, "#address-cells", 2);
    if (cac < 1 || cac > 2 || csc < 1 || csc > 2 || pac < 1 || pac > 2) return -1;
    uint32_t entry = (cac + pac + csc) * 4;
    if (len % entry) return -1;
    uint64_t end = *a + size;                        /* exclusive */
    if (end < *a) return -1;
    for (uint32_t off = 0; off < len; off += entry) {
        uint64_t child = read_cells(r + off, cac);
        uint64_t par = read_cells(r + off + cac * 4, pac);
        uint64_t wlen = read_cells(r + off + (cac + pac) * 4, csc);
        /* Unsigned: an address below the window wraps to a huge offset. */
        if (*a - child >= wlen || end - child > wlen) continue;
        uint64_t out = par + (*a - child);
        if (out < par || out + size < out) return -1;   /* wraps */
        *a = out;
        return 0;
    }
    return -1;
}

/* Move [*a, *a + size), an address in bus's own space, to a CPU address:
 * each bus between it and the root translates once. 0 on success. */
static int to_cpu(const struct fdt *f, int bus, uint64_t *a, uint64_t size) {
    for (int depth = 0; bus >= 0 && depth < MAX_DEPTH; depth++) {
        int up = fdt_parent(f, bus);
        if (up < 0) return 0;                        /* bus is the root */
        if (translate(f, bus, up, a, size)) return -1;
        bus = up;
    }
    return -1;
}

int fdt_reg(const struct fdt *f, int node, int index, uint64_t *addr, uint64_t *size) {
    uint64_t a, s;
    if (fdt_reg_raw(f, node, index, &a, &s)) return -1;
    if (to_cpu(f, fdt_parent(f, node), &a, s)) return -1;
    *addr = a;
    *size = s;
    return 0;
}

int fdt_reg_raw(const struct fdt *f, int node, int index, uint64_t *addr, uint64_t *size) {
    int parent = fdt_parent(f, node);
    if (parent < 0 || index < 0) return -1;
    uint32_t ac = cells(f, parent, "#address-cells", 2);
    uint32_t sc = cells(f, parent, "#size-cells", 1);
    if (ac < 1 || ac > 2 || sc > 2) return -1;
    uint32_t len;
    const uint8_t *reg = fdt_prop(f, node, "reg", &len);
    uint64_t entry = (uint64_t)(ac + sc) * 4;
    if (!reg || ((uint64_t)index + 1) * entry > len) return -1;
    const uint8_t *e = reg + (uint64_t)index * entry;
    uint64_t a = 0, s = 0;
    for (uint32_t i = 0; i < ac; i++) a = a << 32 | fdt_be32(e + 4 * i);
    for (uint32_t i = 0; i < sc; i++) s = s << 32 | fdt_be32(e + 4 * (ac + i));
    *addr = a;
    *size = s;
    return 0;
}

int fdt_by_phandle(const struct fdt *f, uint32_t ph) {
    uint32_t pos = 0, tok;
    for (uint32_t guard = 0; guard < f->size_struct; guard++) {
        uint32_t at = pos;
        if (step(f, &pos, &tok) || tok == FDT_END) return -1;
        if (tok != FDT_BEGIN_NODE) continue;
        uint32_t len;
        const uint8_t *v = fdt_prop(f, (int)at, "phandle", &len);
        if (v && len == 4 && fdt_be32(v) == ph) return (int)at;
    }
    return -1;
}

/* A GIC 3-cell specifier (type, number, flags) as an INTID: SPI n = 32 + n,
 * PPI n = 16 + n; *edge (may be NULL) is 1 for flags 1, 2 (edge), 0 for
 * 4, 8 (level). */
static int gic_decode(const uint8_t *e, uint32_t *intid, int *edge) {
    uint32_t type = fdt_be32(e), num = fdt_be32(e + 4), flags = fdt_be32(e + 8);
    if (type == 0 && num < 988) *intid = 32 + num;        /* SPI */
    else if (type == 1 && num < 16) *intid = 16 + num;    /* PPI */
    else return -1;
    if (edge) *edge = (flags & 0x3) ? 1 : 0;
    return 0;
}

int fdt_interrupt(const struct fdt *f, int node, int index, uint32_t *intid, int *edge) {
    uint32_t len;
    const uint8_t *v = fdt_prop(f, node, "interrupts", &len);
    if (!v || index < 0 || ((uint64_t)index + 1) * 12 > len) return -1;

    /* Find the interrupt parent: the nearest "interrupt-parent". */
    int parent = -1;
    for (int n = node, depth = 0; n >= 0 && depth < MAX_DEPTH; n = fdt_parent(f, n), depth++) {
        uint32_t plen;
        const uint8_t *p = fdt_prop(f, n, "interrupt-parent", &plen);
        if (p && plen == 4) { parent = fdt_by_phandle(f, fdt_be32(p)); break; }
    }
    if (parent < 0) return -1;
    uint32_t clen;
    const uint8_t *cells = fdt_prop(f, parent, "#interrupt-cells", &clen);
    if (!cells || clen != 4 || fdt_be32(cells) != 3) return -1;
    return gic_decode(v + (uint64_t)index * 12, intid, edge);
}

static uint64_t be64(const uint8_t *p) { return (uint64_t)fdt_be32(p) << 32 | fdt_be32(p + 4); }

int fdt_memreserve(const struct fdt *f, int index, uint64_t *addr, uint64_t *size) {
    if (index < 0) return -1;
    for (int i = 0;; i++) {
        uint64_t at = (uint64_t)f->off_rsvmap + 16ull * (uint64_t)i;
        if (at + 16 > f->size) return -1;
        uint64_t a = be64(f->blob + at), s = be64(f->blob + at + 8);
        if (!a && !s) return -1;                 /* terminator */
        if (i == index) { *addr = a; *size = s; return 0; }
    }
}

int fdt_child(const struct fdt *f, int node, int index) {
    if (!is_node(f, node) || index < 0) return -1;
    uint32_t pos = (uint32_t)node, tok;
    int depth = 0, seen = 0;
    if (step(f, &pos, &tok)) return -1;
    for (uint32_t guard = 0; guard < f->size_struct; guard++) {
        uint32_t at = pos;
        if (step(f, &pos, &tok) || tok == FDT_END) return -1;
        if (tok == FDT_BEGIN_NODE) {
            if (depth == 0 && seen++ == index) return (int)at;
            depth++;
        } else if (tok == FDT_END_NODE) {
            if (depth == 0) return -1;
            depth--;
        }
    }
    return -1;
}

int fdt_cpu_ids(const struct fdt *f, uint64_t *ids, int max) {
    int cpus = fdt_find_path(f, "/cpus"), n = 0;
    for (int i = 0, c; cpus >= 0 && n < max && (c = fdt_child(f, cpus, i)) >= 0; i++) {
        uint32_t len;
        const char *type = fdt_prop(f, c, "device_type", &len);
        if (!type || len != 4 || type[3] || !str_eq(type, "cpu")) continue;
        const char *st = fdt_prop(f, c, "status", &len);
        if (st && (!len || st[len - 1] || (!str_eq(st, "okay") && !str_eq(st, "ok")))) continue;
        uint64_t id, size;
        if (fdt_reg_raw(f, c, 0, &id, &size)) continue;
        ids[n++] = id;
    }
    return n;
}

/* ---- PCI host bridges (see fdt.h for the sources) ---- */

/* An n-cell property as a whole number of cells, or NULL. */
static const uint8_t *cell_prop(const struct fdt *f, int node, const char *name, uint32_t *ncells) {
    uint32_t len;
    const uint8_t *v = fdt_prop(f, node, name, &len);
    if (!v || len % 4) return NULL;
    *ncells = len / 4;
    return v;
}

int fdt_pci_windows(const struct fdt *f, int host, struct fdt_pci_window *w, int max) {
    int parent = fdt_parent(f, host);
    if (parent < 0 || max < 0) return -1;
    uint32_t cac = cells(f, host, "#address-cells", 0), csc = cells(f, host, "#size-cells", 0);
    uint32_t pac = cells(f, parent, "#address-cells", 2);
    if (cac != 3 || csc < 1 || csc > 2 || pac < 1 || pac > 2) return -1;
    uint32_t n;
    const uint8_t *r = cell_prop(f, host, "ranges", &n);
    uint32_t entry = cac + pac + csc;
    if (!r || n == 0 || n % entry) return -1;
    int stored = 0;
    for (uint32_t i = 0; i < n; i += entry) {
        const uint8_t *e = r + 4 * i;
        uint32_t hi = fdt_be32(e);
        uint32_t space = hi >> 24 & 3;
        /* Configuration space, aliased (t, bit 29) and entries with the
         * must-be-zero bits 28:26 set are not windows. */
        if (space == 0 || (hi & 0x3c000000)) continue;
        uint64_t pci = read_cells(e + 4, 2);
        uint64_t cpu = read_cells(e + 12, pac);
        uint64_t size = read_cells(e + 4 * (cac + pac), csc);
        /* The exclusive end may be exactly 2^64; past it wraps. */
        if (size && (pci + (size - 1) < pci || cpu + (size - 1) < cpu)) return -1;
        if (to_cpu(f, parent, &cpu, size)) return -1;
        if (stored < max) {
            w[stored].space = space;
            w[stored].prefetch = hi >> 30 & 1;
            w[stored].pci = pci;
            w[stored].cpu = cpu;
            w[stored].size = size;
            stored++;
        }
    }
    return stored;
}

int fdt_pci_bus_range(const struct fdt *f, int host, uint32_t *first, uint32_t *last) {
    uint32_t len;
    const uint8_t *v = fdt_prop(f, host, "bus-range", &len);
    if (!v) { *first = 0; *last = 255; return 0; }
    if (len != 8) return -1;
    uint32_t a = fdt_be32(v), b = fdt_be32(v + 4);
    if (b < a || b > 255) return -1;
    *first = a;
    *last = b;
    return 0;
}

int fdt_pci_intx(const struct fdt *f, int host, uint32_t phys_hi, uint32_t pin,
                 uint32_t *intid, int *edge) {
    if (pin < 1 || pin > 4) return -1;
    uint32_t ac = cells(f, host, "#address-cells", 0), ic = cells(f, host, "#interrupt-cells", 0);
    if (ac != 3 || ic != 1) return -1;
    uint32_t key[4] = { phys_hi, 0, 0, pin }, mask[4] = { ~0u, ~0u, ~0u, ~0u };
    uint32_t n;
    const uint8_t *m = cell_prop(f, host, "interrupt-map-mask", &n);
    if (m) {
        if (n != 4) return -1;
        for (int i = 0; i < 4; i++) mask[i] = fdt_be32(m + 4 * i);
    } else if (fdt_prop(f, host, "interrupt-map-mask", &n)) {
        return -1;                                   /* not whole cells */
    }
    for (int i = 0; i < 4; i++) key[i] &= mask[i];

    const uint8_t *map = cell_prop(f, host, "interrupt-map", &n);
    if (!map) return -1;
    /* Entries differ in length (the parent decides its cells), so walk with
     * a cell index and check what is left before every read. */
    for (uint32_t i = 0; i < n;) {
        if (n - i < 5) return -1;
        const uint8_t *e = map + 4 * i;
        int match = 1;
        for (int k = 0; k < 4; k++) match &= fdt_be32(e + 4 * k) == key[k];
        int parent = fdt_by_phandle(f, fdt_be32(e + 16));
        if (parent < 0) return -1;
        uint32_t pac = cells(f, parent, "#address-cells", 0);
        uint32_t pic = cells(f, parent, "#interrupt-cells", 0);
        if (pac > 4 || pic < 1 || pic > 4) return -1;
        i += 5;
        if (n - i < pac + pic) return -1;
        const uint8_t *spec = map + 4 * (i + pac);
        i += pac + pic;
        if (!match) continue;
        uint32_t clen;
        if (pic != 3 || !fdt_prop(f, parent, "interrupt-controller", &clen)) return -1;
        return gic_decode(spec, intid, edge);
    }
    return -1;
}

static int is_msi_controller(const struct fdt *f, int node) {
    uint32_t len;
    return node >= 0 && fdt_prop(f, node, "msi-controller", &len) != NULL;
}

int fdt_pci_msi(const struct fdt *f, int host, uint32_t rid, int *ctrl, uint32_t *id) {
    uint32_t n, len;
    const uint8_t *map = cell_prop(f, host, "msi-map", &n);
    if (map) {
        if (n % 4) return -1;
        uint32_t mask = ~0u;
        const uint8_t *m = fdt_prop(f, host, "msi-map-mask", &len);
        if (m) {
            if (len != 4) return -1;
            mask = fdt_be32(m);
        }
        uint32_t r = rid & mask;
        for (uint32_t i = 0; i < n; i += 4) {
            const uint8_t *e = map + 4 * i;
            uint32_t base = fdt_be32(e), msi_base = fdt_be32(e + 8), count = fdt_be32(e + 12);
            if (r - base >= count) continue;         /* unsigned: below base wraps */
            uint32_t out = msi_base + (r - base);
            if (out < msi_base) return -1;           /* wraps */
            int c = fdt_by_phandle(f, fdt_be32(e + 4));
            if (!is_msi_controller(f, c)) return -1;
            *ctrl = c;
            *id = out;
            return 0;
        }
        return -1;
    }
    if (fdt_prop(f, host, "msi-map", &len)) return -1;   /* not whole cells */
    const uint8_t *p = fdt_prop(f, host, "msi-parent", &len);
    if (!p || len != 4 || rid > 0xffff) return -1;
    int c = fdt_by_phandle(f, fdt_be32(p));
    if (!is_msi_controller(f, c)) return -1;
    *ctrl = c;
    *id = rid;
    return 0;
}
