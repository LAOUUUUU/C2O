/* Translation table builder. Our own code, written from the Arm ARM
 * chapter D8 (VMSAv8-64 translation: descriptor formats, 4 KiB granule
 * levels, AttrIndx/AP/SH/AF/PXN/UXN). */
#include "pgtable.h"

#define DESC_VALID      1ull
#define DESC_TABLE      3ull            /* level 0-2: next-level table */
#define DESC_BLOCK      1ull            /* level 1-2: block */
#define DESC_PAGE       3ull            /* level 3: page */
#define ATTR_DEVICE     (0ull << 2)     /* MAIR index 0: Device-nGnRE */
#define ATTR_NORMAL     (1ull << 2)     /* MAIR index 1: Normal write-back */
#define AP_EL0          (1ull << 6)     /* AP[1]: EL0 may access */
#define AP_RO           (1ull << 7)
#define SH_INNER        (3ull << 8)
#define AF              (1ull << 10)
#define NG              (1ull << 11)    /* not global: tagged with the ASID */
#define PXN             (1ull << 53)
#define UXN             (1ull << 54)
#define ADDR_MASK       0x0000fffffffff000ull
#define BLOCK_2M        (2ull << 20)

static uint64_t *table(const struct pgtable *pt, uint64_t pa) {
    return (uint64_t *)(uintptr_t)(pa + pt->va_offset);
}

static uint64_t new_table(struct pgtable *pt) {
    uint64_t pa = pt->alloc();
    if (!pa) return 0;
    uint64_t *t = table(pt, pa);
    for (int i = 0; i < 512; i++) t[i] = 0;
    return pa;
}

int pt_init(struct pgtable *pt, uint64_t (*alloc)(void), uint64_t va_offset) {
    pt->alloc = alloc;
    pt->va_offset = va_offset;
    pt->root = new_table(pt);
    return pt->root ? 0 : -1;
}

static unsigned index_of(uint64_t va, int level) { return (unsigned)(va >> (39 - 9 * level)) & 511; }

static uint64_t leaf_attrs(unsigned flags) {
    if (flags & PT_UNONE)   /* user space, no EL0 access: AP = EL1 read-only */
        return AF | NG | AP_RO | PXN | UXN | ATTR_NORMAL | SH_INNER;
    if (flags & PT_U) {
        /* A user page: EL0 access, per-process (ASID), never run by the
         * kernel; PT_X is EL0 execute permission. */
        uint64_t a = AF | NG | AP_EL0 | PXN | ATTR_NORMAL | SH_INNER;
        if (!(flags & PT_W)) a |= AP_RO;
        if (!(flags & PT_X)) a |= UXN;
        return a;
    }
    uint64_t a = AF | UXN;                          /* nothing runs at EL0 from here */
    if (flags & PT_DEVICE) a |= ATTR_DEVICE | PXN;
    else a |= ATTR_NORMAL | SH_INNER;
    if (!(flags & PT_W)) a |= AP_RO;
    if (!(flags & PT_X)) a |= PXN;
    return a;
}

/* The table entry for va at level, creating tables on the way. */
static uint64_t *walk_create(struct pgtable *pt, uint64_t va, int level) {
    uint64_t *t = table(pt, pt->root);
    for (int l = 0; l < level; l++) {
        uint64_t *e = &t[index_of(va, l)];
        if (!(*e & DESC_VALID)) {
            uint64_t pa = new_table(pt);
            if (!pa) return 0;
            *e = pa | DESC_TABLE;
        } else if ((*e & 3) != DESC_TABLE) {
            return 0;                                 /* a block is in the way */
        }
        t = table(pt, *e & ADDR_MASK);
    }
    return &t[index_of(va, level)];
}

static int set_entry(uint64_t *e, uint64_t want) {
    if (!(*e & DESC_VALID)) { *e = want; return 0; }
    return *e == want ? 0 : -1;
}

/* A 48-bit address in either half: bits 63:48 all 0 or all 1. */
static int canonical(uint64_t va) { uint64_t top = va >> 48; return top == 0 || top == 0xffff; }

int pt_map(struct pgtable *pt, uint64_t va, uint64_t pa, uint64_t size, unsigned flags) {
    if (!size || ((va | pa | size) & 0xfff)) return -1;
    if (!canonical(va) || !canonical(va + size - 1) || (va >> 48) != ((va + size - 1) >> 48)) return -1;
    if (pa >> 48 || (pa + size - 1) >> 48 || pa + size < pa) return -1;
    if ((flags & PT_W) && (flags & PT_X)) return -1;  /* W^X */
    if ((flags & PT_DEVICE) && (flags & PT_X)) return -1;
    if ((flags & PT_DEVICE) && (flags & PT_U)) return -1;   /* no user device mappings yet */
    if ((flags & PT_UNONE) && (flags & (PT_U | PT_W | PT_X | PT_DEVICE | PT_BLOCKS))) return -1;
    uint64_t attrs = leaf_attrs(flags);
    while (size) {
        uint64_t *e;
        uint64_t step;
        if ((flags & PT_BLOCKS) && !(va % BLOCK_2M) && !(pa % BLOCK_2M) && size >= BLOCK_2M) {
            e = walk_create(pt, va, 2);
            if (!e || ((*e & DESC_VALID) && (*e & 3) == DESC_TABLE)) return -1;
            if (set_entry(e, pa | attrs | DESC_BLOCK)) return -1;
            step = BLOCK_2M;
        } else {
            e = walk_create(pt, va, 3);
            if (!e || set_entry(e, pa | attrs | DESC_PAGE)) return -1;
            step = 0x1000;
        }
        va += step;
        pa += step;
        size -= step;
    }
    return 0;
}

/* The leaf descriptor for va, or -1. */
static int find_leaf(const struct pgtable *pt, uint64_t va, uint64_t *desc, int *level) {
    uint64_t *t = table(pt, pt->root);
    for (int l = 0; l <= 3; l++) {
        uint64_t e = t[index_of(va, l)];
        if (!(e & DESC_VALID)) return -1;
        if (l == 3) {
            if ((e & 3) != DESC_PAGE) return -1;      /* 01 at level 3 is reserved */
        } else if ((e & 3) == DESC_BLOCK) {
            if (l == 0) return -1;                      /* no level 0 blocks with 4 KiB */
        } else {
            t = table(pt, e & ADDR_MASK);
            continue;
        }
        *desc = e;
        *level = l;
        return 0;
    }
    return -1;
}

int pt_descriptor(const struct pgtable *pt, uint64_t va, uint64_t *desc, int *level) {
    return find_leaf(pt, va, desc, level);
}

int pt_translate(const struct pgtable *pt, uint64_t va, uint64_t *pa, uint64_t *flags) {
    uint64_t e;
    int l;
    if (!canonical(va) || find_leaf(pt, va, &e, &l)) return -1;
    uint64_t span = 1ull << (39 - 9 * l);              /* bytes one entry covers */
    *pa = (e & ADDR_MASK & ~(span - 1)) | (va & (span - 1));
    uint64_t f = PT_R;
    if (!(e & AP_RO)) f |= PT_W;
    if (e & AP_EL0) {
        f |= PT_U;
        if (!(e & UXN)) f |= PT_X;
    } else if (e & NG) {
        f |= PT_UNONE;   /* a user-space page EL0 can't touch */
    } else if (!(e & PXN)) {
        f |= PT_X;
    }
    if ((e & (7ull << 2)) == ATTR_DEVICE) f |= PT_DEVICE;
    if (l < 3) f |= PT_BLOCKS;
    *flags = f;
    return 0;
}

/* The level 3 entry for va if it holds a page mapping, else 0. */
static uint64_t *page_entry(const struct pgtable *pt, uint64_t va) {
    uint64_t *t = table(pt, pt->root);
    for (int l = 0; l < 3; l++) {
        uint64_t e = t[index_of(va, l)];
        if ((e & 3) != DESC_TABLE) return 0;   /* invalid, or a block */
        t = table(pt, e & ADDR_MASK);
    }
    uint64_t *e = &t[index_of(va, 3)];
    return (*e & 3) == DESC_PAGE ? e : 0;
}

uint64_t pt_next_page(const struct pgtable *pt, uint64_t va, uint64_t end) {
    va &= ~0xfffull;
    while (va < end) {
        const uint64_t *t = table(pt, pt->root);
        uint64_t span = 0x1000;
        int l = 0;
        for (; l < 3; l++) {
            uint64_t e = t[index_of(va, l)];
            if ((e & 3) != DESC_TABLE) break;   /* nothing (or a block) under this entry */
            t = table(pt, e & ADDR_MASK);
        }
        if (l < 3) span = 1ull << (39 - 9 * l);
        else if ((t[index_of(va, 3)] & 3) == DESC_PAGE) return va;
        uint64_t next = (va & ~(span - 1)) + span;
        if (next <= va) break;                  /* the top of the address space */
        va = next;
    }
    return end;
}

int pt_prealloc(struct pgtable *pt, uint64_t va, uint64_t size) {
    if (!size || ((va | size) & 0xfff) || va + size < va) return -1;
    for (uint64_t a = va & ~(BLOCK_2M - 1); a < va + size; a += BLOCK_2M)
        if (!walk_create(pt, a, 3)) return -1;
    return 0;
}

int pt_unmap(struct pgtable *pt, uint64_t va, uint64_t size) {
    if (!size || ((va | size) & 0xfff) || va + size < va) return -1;
    for (uint64_t a = va; a < va + size; a += 0x1000)
        if (!page_entry(pt, a)) return -1;
    for (uint64_t a = va; a < va + size; a += 0x1000) *page_entry(pt, a) = 0;
    return 0;
}

static void free_level(struct pgtable *pt, uint64_t table_pa, int level, void (*free_page)(uint64_t),
                       int free_leaves) {
    uint64_t *t = table(pt, table_pa);
    for (int i = 0; i < 512; i++) {
        uint64_t e = t[i];
        if (!(e & DESC_VALID)) continue;
        if (level < 3 && (e & 3) == DESC_TABLE) free_level(pt, e & ADDR_MASK, level + 1, free_page, free_leaves);
        else if (level == 3 && (e & 3) == DESC_PAGE && free_leaves) free_page(e & ADDR_MASK);
        t[i] = 0;
    }
    free_page(table_pa);
}

void pt_free(struct pgtable *pt, void (*free_page)(uint64_t pa), int free_leaves) {
    if (pt->root) free_level(pt, pt->root, 0, free_page, free_leaves);
    pt->root = 0;
}
