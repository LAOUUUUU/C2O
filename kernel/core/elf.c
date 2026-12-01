/* ELF64 static executables for AArch64. Our own code, written from the
 * System V ABI ELF specification (file header, program headers, notes) and
 * the ELF for the Arm 64-bit Architecture supplement (EM_AARCH64 = 183).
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
#define MAX_PHDRS 16
#define ET_EXEC 2
#define EM_AARCH64 183
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3
#define PT_NOTE 4
#define PF_X 1
#define PF_W 2
#define PAGE 0x1000ull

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

int elf_load(const void *file, size_t len, struct exec_image *img) {
    const uint8_t *f = file;
    memset(img, 0, sizeof *img);
    if (!f || len < EHDR_SIZE) return ELF_ESHORT;
    if (f[0] != 0x7f || f[1] != 'E' || f[2] != 'L' || f[3] != 'F') return ELF_EMAGIC;
    if (f[4] != 2 || f[5] != 1 || f[6] != 1 || rd32(f + 20) != 1 || rd16(f + 52) < EHDR_SIZE)
        return ELF_ECLASS;
    if (rd16(f + 18) != EM_AARCH64) return ELF_EMACHINE;
    if (rd16(f + 16) != ET_EXEC) return ELF_ETYPE;
    uint64_t phoff = rd64(f + 32);
    unsigned phnum = rd16(f + 56);
    if (rd16(f + 54) != PHDR_SIZE || phnum == 0 || phnum > MAX_PHDRS) return ELF_EPHDR;
    if (!in_file(phoff, (uint64_t)phnum * PHDR_SIZE, len)) return ELF_ESHORT;

    int nloads = 0;
    uint64_t total = 0;   /* bytes of memory the segments ask for */
    for (unsigned i = 0; i < phnum; i++) {
        const uint8_t *ph = f + phoff + (uint64_t)i * PHDR_SIZE;
        uint32_t type = rd32(ph), flags = rd32(ph + 4);
        uint64_t off = rd64(ph + 8), vaddr = rd64(ph + 16), filesz = rd64(ph + 32), memsz = rd64(ph + 40);
        if (type == PT_INTERP || type == PT_DYNAMIC) return ELF_EDYN;
        if (type == PT_NOTE) {
            int r = read_notes(f, len, off, filesz, img->personality);
            if (r) return r;
            continue;
        }
        if (type != PT_LOAD) continue;
        if (filesz > memsz || !in_file(off, filesz, len)) return ELF_ESEG;
        if (!memsz) continue;
        if (vaddr < USER_MIN || vaddr > USER_IMAGE_TOP || memsz > USER_IMAGE_TOP - vaddr) return ELF_ESEG;
        if ((flags & PF_W) && (flags & PF_X)) return ELF_EWX;
        total += memsz;   /* each memsz < 2^47: no wrap over 16 segments */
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
    return ELF_OK;
}

const struct binfmt elf_binfmt = { "elf", elf_probe, elf_load };
