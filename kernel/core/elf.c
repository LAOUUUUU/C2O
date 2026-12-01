/* ELF64 static executables for AArch64. Our own code, written from the
 * System V ABI ELF specification (file header, program headers, notes,
 * the dynamic section) and the ELF for the Arm 64-bit Architecture
 * supplement (EM_AARCH64 = 183, R_AARCH64_RELATIVE = 1027).
 * Every field is read with explicit little-endian loads at checked
 * offsets, so no input can make the parser read outside the file. */
#include "c2o_abi.h"
#include "elf.h"

#ifdef C2O_KERNEL
#include "kernel.h"
#else
#include <string.h>
#endif

#define EHDR_SIZE 64
#define PHDR_SIZE 56
#define ET_EXEC 2
#define ET_DYN 3
#define EM_AARCH64 183
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3
#define PT_NOTE 4
#define PF_X 1
#define PF_W 2
#define PAGE 0x1000ull
/* Dynamic tags (System V gABI) and the one relocation a static PIE may
 * carry (ELF for the Arm 64-bit Architecture: R_AARCH64_RELATIVE = 1027,
 * symbol 0: B + A). */
#define DT_NULL 0
#define DT_NEEDED 1
#define DT_PLTRELSZ 2
#define DT_RELA 7
#define DT_RELASZ 8
#define DT_RELAENT 9
#define DT_REL 17
#define DT_RELSZ 18
#define DT_RELENT 19
#define DT_JMPREL 23
#define DT_RELRSZ 35
#define DT_RELR 36
#define DT_RELRENT 37
#define RELA_SIZE 24
#define R_AARCH64_RELATIVE 1027
#define MAX_PIE_ALIGN (1ull << 30)

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t *p) { return rd32(p) | (uint64_t)rd32(p + 4) << 32; }

int elf_probe(const void *head, size_t len) {
    const uint8_t *h = head;
    if (!h || len < EHDR_SIZE) return 0;
    return h[0] == 0x7f && h[1] == 'E' && h[2] == 'L' && h[3] == 'F' && h[4] == 2 /* 64-bit */ &&
           h[5] == 1 /* little-endian */ && rd16(h + 18) == EM_AARCH64;
}

/* [off, off+size) lies inside a file of len bytes. */
static int in_file(uint64_t off, uint64_t size, size_t len) {
    return off <= len && size <= len - off;
}

/* Our personality note in [off, off+size), if any. */
static int read_notes(const uint8_t *f, size_t len, uint64_t off, uint64_t size, char *name) {
    if (!in_file(off, size, len)) return ELF_ENOTE;
    const uint8_t *p = f + off;
    uint64_t at = 0;
    while (at < size) {
        if (size - at < 12) return ELF_ENOTE;
        uint64_t namesz = rd32(p + at), descsz = rd32(p + at + 4);
        uint32_t type = rd32(p + at + 8);
        uint64_t name_off = at + 12, desc_off = name_off + ((namesz + 3) & ~3ull);
        uint64_t next = desc_off + ((descsz + 3) & ~3ull);   /* sizes are 32-bit: no wrap */
        if (next > size) return ELF_ENOTE;
        if (namesz == 4 && !memcmp(p + name_off, "C2O", 4) && type == C2O_NOTE_PERSONALITY) {
            const uint8_t *d = p + desc_off;
            /* NUL-terminated, 1 to PERSONALITY_NAME_MAX - 1 characters. */
            if (descsz < 2 || descsz > PERSONALITY_NAME_MAX || d[descsz - 1] != 0) return ELF_ENOTE;
            for (uint64_t i = 0; i + 1 < descsz; i++)
                if (!d[i]) return ELF_ENOTE;
            if (name[0] && memcmp(name, d, descsz)) return ELF_ENOTE;   /* two different */
            memcpy(name, d, descsz);
        }
        at = next;
    }
    return ELF_OK;
}

/* The file offset of [va, va+size) if it lies inside one loadable
 * segment's file bytes (unslid addresses), else -1. */
static int va_to_off(const uint8_t *f, uint64_t phoff, unsigned phnum, uint64_t va, uint64_t size, uint64_t *off) {
    for (unsigned i = 0; i < phnum; i++) {
        const uint8_t *ph = f + phoff + (uint64_t)i * PHDR_SIZE;
        if (rd32(ph) != PT_LOAD) continue;
        uint64_t o = rd64(ph + 8), v = rd64(ph + 16), fs = rd64(ph + 32);
        if (va >= v && va - v <= fs && size <= fs - (va - v)) {
            *off = o + (va - v);
            return 0;
        }
    }
    return -1;
}

/* [va, va+8) inside one of the image's segments (unslid). */
static int in_image(const struct exec_image *img, uint64_t va) {
    for (int i = 0; i < img->nseg; i++) {
        const struct exec_seg *s = &img->seg[i];
        if (!(s->flags & SEG_RESERVE) && va >= s->vaddr && va - s->vaddr <= s->memsz && s->memsz - (va - s->vaddr) >= 8)
            return 1;
    }
    return 0;
}

/* Find the RELA table of an ET_DYN file through its PT_DYNAMIC segment:
 * ELF_OK and the table offset and size (0 and 0: none), or an error. Only the tags
 * a static PIE needs are accepted with content; anything that asks for a
 * dynamic linker is refused. */
static int find_rela(const uint8_t *f, size_t len, uint64_t phoff, unsigned phnum, uint64_t *rela_off,
                     uint64_t *rela_size) {
    *rela_off = *rela_size = 0;
    uint64_t dyn_off = 0, dyn_size = 0;
    int ndyn = 0;
    for (unsigned i = 0; i < phnum; i++) {
        const uint8_t *ph = f + phoff + (uint64_t)i * PHDR_SIZE;
        if (rd32(ph) == PT_DYNAMIC) {
            dyn_off = rd64(ph + 8);
            dyn_size = rd64(ph + 32);
            ndyn++;
        }
    }
    if (!ndyn) return ELF_OK;
    if (ndyn > 1 || !in_file(dyn_off, dyn_size, len) || dyn_size % 16) return ELF_ERELOC;
    uint64_t rela = 0, relasz = 0, relaent = 0;
    int have_rela = 0, have_sz = 0;
    for (uint64_t at = 0; at < dyn_size; at += 16) {
        uint64_t tag = rd64(f + dyn_off + at), val = rd64(f + dyn_off + at + 8);
        if (tag == DT_NULL) break;
        switch (tag) {
        case DT_NEEDED: case DT_REL: case DT_RELSZ: case DT_RELENT: case DT_RELR: case DT_RELRSZ:
        case DT_RELRENT:
            return ELF_EDYN;
        case DT_PLTRELSZ:
            if (val) return ELF_EDYN;
            break;
        case DT_JMPREL:
            if (val) return ELF_EDYN;
            break;
        case DT_RELA: if (have_rela++) return ELF_ERELOC; rela = val; break;
        case DT_RELASZ: if (have_sz++) return ELF_ERELOC; relasz = val; break;
        case DT_RELAENT: relaent = val; break;
        default: break;   /* hash, symbol and string tables, flags, debug: not ours to use */
        }
    }
    if (!relasz) return have_rela && !have_sz ? ELF_ERELOC : ELF_OK;
    if (!have_rela || (relaent && relaent != RELA_SIZE) || relasz % RELA_SIZE) return ELF_ERELOC;
    if (va_to_off(f, phoff, phnum, rela, relasz, rela_off)) return ELF_ERELOC;
    if (!in_file(*rela_off, relasz, len)) return ELF_ERELOC;
    *rela_size = relasz;
    return ELF_OK;
}

int elf_relocate(const void *file, size_t len, const struct exec_image *img, uint64_t slide,
                 int (*write64)(void *ctx, uint64_t va, uint64_t value), void *ctx) {
    const uint8_t *f = file;
    if (!f || len < EHDR_SIZE || rd16(f + 16) != ET_DYN) return ELF_OK;
    uint64_t phoff = rd64(f + 32), off, size;
    unsigned phnum = rd16(f + 56);
    if (phnum > ELF_MAX_PHDRS || !in_file(phoff, (uint64_t)phnum * PHDR_SIZE, len)) return ELF_ERELOC;
    int r = find_rela(f, len, phoff, phnum, &off, &size);
    if (r) return r;
    for (uint64_t at = 0; at < size; at += RELA_SIZE) {
        const uint8_t *e = f + off + at;
        uint64_t where = rd64(e), info = rd64(e + 8), addend = rd64(e + 16);
        if (info != R_AARCH64_RELATIVE || (where & 7) || !in_image(img, where)) return ELF_ERELOC;
        if (write64 && (r = write64(ctx, where + slide, addend + slide))) return r;
    }
    return ELF_OK;
}

int elf_load(const void *file, size_t len, struct exec_image *img) {
    const uint8_t *f = file;
    memset(img, 0, sizeof *img);
    if (!f || len < EHDR_SIZE) return ELF_ESHORT;
    if (f[0] != 0x7f || f[1] != 'E' || f[2] != 'L' || f[3] != 'F') return ELF_EMAGIC;
    if (f[4] != 2 || f[5] != 1 || f[6] != 1 || rd32(f + 20) != 1 || rd16(f + 52) < EHDR_SIZE)
        return ELF_ECLASS;
    if (rd16(f + 18) != EM_AARCH64) return ELF_EMACHINE;
    unsigned type = rd16(f + 16);
    if (type != ET_EXEC && type != ET_DYN) return ELF_ETYPE;
    int pie = type == ET_DYN;
    uint64_t phoff = rd64(f + 32);
    unsigned phnum = rd16(f + 56);
    if (rd16(f + 54) != PHDR_SIZE || phnum == 0 || phnum > ELF_MAX_PHDRS) return ELF_EPHDR;
    if (!in_file(phoff, (uint64_t)phnum * PHDR_SIZE, len)) return ELF_ESHORT;

    int nloads = 0;
    uint64_t total = 0;   /* bytes of memory the segments ask for */
    uint64_t align = EXEC_ALIGN_DEFAULT;
    for (unsigned i = 0; i < phnum; i++) {
        const uint8_t *ph = f + phoff + (uint64_t)i * PHDR_SIZE;
        uint32_t type = rd32(ph), flags = rd32(ph + 4);
        uint64_t off = rd64(ph + 8), vaddr = rd64(ph + 16), filesz = rd64(ph + 32), memsz = rd64(ph + 40);
        uint64_t palign = rd64(ph + 48);
        if (type == PT_INTERP || (type == PT_DYNAMIC && !pie)) return ELF_EDYN;
        if (type == PT_NOTE) {
            int r = read_notes(f, len, off, filesz, img->personality);
            if (r) return r;
            continue;
        }
        if (type != PT_LOAD) continue;
        if (filesz > memsz || !in_file(off, filesz, len)) return ELF_ESEG;
        if (!memsz) continue;
        /* A static PIE is placed by the kernel: its addresses only have to
         * fit under the image top; the slid ones are checked again. */
        if ((!pie && vaddr < USER_MIN) || vaddr > USER_IMAGE_TOP || memsz > USER_IMAGE_TOP - vaddr) return ELF_ESEG;
        if ((flags & PF_W) && (flags & PF_X)) return ELF_EWX;
        if (pie && palign > align) {
            if (palign & (palign - 1) || palign > MAX_PIE_ALIGN) return ELF_ESEG;
            align = palign;
        }
        total += memsz;   /* each memsz < 2^47: no wrap over 128 segments */
        if (total > USER_IMAGE_MAX) return ELF_ESEG;
        if (nloads == EXEC_MAX_SEGS) return ELF_ENOSEG;
        /* Each page gets one set of permissions: no two segments may
         * share one. */
        uint64_t lo = vaddr & ~(PAGE - 1), hi = (vaddr + memsz + PAGE - 1) & ~(PAGE - 1);
        for (int j = 0; j < nloads; j++) {
            const struct exec_seg *s = &img->seg[j];
            uint64_t slo = s->vaddr & ~(PAGE - 1), shi = (s->vaddr + s->memsz + PAGE - 1) & ~(PAGE - 1);
            if (lo < shi && slo < hi) return ELF_EOVERLAP;
        }
        struct exec_seg *s = &img->seg[nloads++];
        s->vaddr = vaddr;
        s->memsz = memsz;
        s->offset = off;
        s->filesz = filesz;
        s->flags = SEG_R | (flags & PF_W ? SEG_W : 0) | (flags & PF_X ? SEG_X : 0);
    }
    if (!nloads) return ELF_ENOSEG;
    img->nseg = nloads;

    uint64_t entry = rd64(f + 24);
    int entry_ok = 0;
    for (int j = 0; j < nloads; j++) {
        const struct exec_seg *s = &img->seg[j];
        if ((s->flags & SEG_X) && entry >= s->vaddr && entry - s->vaddr < s->memsz) entry_ok = 1;
    }
    if (!entry_ok || (entry & 3)) return ELF_EENTRY;
    img->entry = entry;
    if (pie) {
        img->flags = IMG_RELOC;
        img->align = align;
        int r = elf_relocate(file, len, img, 0, 0, 0);   /* every relocation must be one we apply */
        if (r) return r;
    }
    return ELF_OK;
}

#ifdef C2O_KERNEL
#include "exec.h"
static int write_slid(void *ctx, uint64_t va, uint64_t value) {
    return exec_write(ctx, va, &value, 8);
}
static int elf_fixup(struct exec_ctx *x, const void *file, size_t len, const struct exec_image *img, uint64_t slide) {
    return elf_relocate(file, len, img, slide, write_slid, x);
}
const struct binfmt elf_binfmt = { "elf", elf_probe, elf_load, elf_fixup };
#else
const struct binfmt elf_binfmt = { "elf", elf_probe, elf_load, 0 };
#endif
