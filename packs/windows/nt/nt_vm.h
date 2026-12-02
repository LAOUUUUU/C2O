/* The NT personality's memory calls (W2): NtAllocateVirtualMemory,
 * NtFreeVirtualMemory, NtProtectVirtualMemory, NtQueryVirtualMemory, and
 * the private "map image" call ntdll loads DLLs with. Pure: every kernel
 * service comes through struct nt_vm_ops, so the host test runs the same
 * code against a page model (tests/host/test_ntvm.c).
 *
 * Semantics from Microsoft's VirtualAlloc, VirtualFree, VirtualProtect and
 * MEMORY_BASIC_INFORMATION pages and the WDK's ZwAllocateVirtualMemory,
 * ZwFreeVirtualMemory, ZwQueryVirtualMemory pages; NtProtectVirtualMemory's
 * parameter list is [community] (ntdoc). See
 * research/windows-track/EXTERNAL-w2-loader-vm.md and
 * docs/decisions/020-dlls-and-the-ntdll-loader.md. Our own code. */
#ifndef C2O_NT_VM_H
#define C2O_NT_VM_H
#include <stddef.h>
#include <stdint.h>
#include "c2o_abi.h"
#include "pe.h"

/* MEM_* ([VirtualAlloc], [VirtualFree], [MEMORY_BASIC_INFORMATION]). */
#define NT_MEM_COMMIT   0x00001000u
#define NT_MEM_RESERVE  0x00002000u
#define NT_MEM_DECOMMIT 0x00004000u
#define NT_MEM_RELEASE  0x00008000u
#define NT_MEM_FREE     0x00010000u
#define NT_MEM_PRIVATE  0x00020000u
#define NT_MEM_IMAGE    0x01000000u
#define NT_MEM_TOP_DOWN 0x00100000u

/* PAGE_* ([Memory protection constants]). */
#define NT_PAGE_NOACCESS          0x001u
#define NT_PAGE_READONLY          0x002u
#define NT_PAGE_READWRITE         0x004u
#define NT_PAGE_WRITECOPY         0x008u
#define NT_PAGE_EXECUTE           0x010u
#define NT_PAGE_EXECUTE_READ      0x020u
#define NT_PAGE_EXECUTE_READWRITE 0x040u
#define NT_PAGE_EXECUTE_WRITECOPY 0x080u
#define NT_PAGE_GUARD             0x100u
#define NT_PAGE_NOCACHE           0x200u
#define NT_PAGE_WRITECOMBINE      0x400u

/* NTSTATUS for these calls ([MS-ERREF] 2.3.1). */
#define NT_ST_SUCCESS                 0x00000000u
#define NT_ST_INVALID_INFO_CLASS      0xC0000003u
#define NT_ST_INFO_LENGTH_MISMATCH    0xC0000004u
#define NT_ST_ACCESS_VIOLATION        0xC0000005u
#define NT_ST_INVALID_HANDLE          0xC0000008u
#define NT_ST_INVALID_PARAMETER       0xC000000Du
#define NT_ST_NO_MEMORY               0xC0000017u
#define NT_ST_CONFLICTING_ADDRESSES   0xC0000018u
#define NT_ST_NOT_MAPPED_VIEW         0xC0000019u
#define NT_ST_NOT_COMMITTED           0xC000002Du
#define NT_ST_OBJECT_NAME_NOT_FOUND   0xC0000034u
#define NT_ST_INVALID_PAGE_PROTECTION 0xC0000045u
#define NT_ST_INVALID_IMAGE_FORMAT    0xC000007Bu
#define NT_ST_FREE_VM_NOT_AT_BASE     0xC000009Fu
#define NT_ST_MEMORY_NOT_ALLOCATED    0xC00000A0u
#define NT_ST_NOT_SUPPORTED           0xC00000BBu
#define NT_ST_INVALID_PARAMETER_N(n)  (0xC00000EFu + (n) - 1)   /* _1 = 0xC00000EF, _2 = 0xC00000F0 ... */

/* What the kernel lends this code: the calling process's memory (the
 * K8 services vm_*, c2o_abi.h flags and errors), uaccess copies, and the
 * kernel heap. */
struct nt_vm_ops {
    long (*map)(uint64_t addr, uint64_t len, unsigned prot, unsigned flags, long fd, uint64_t off);
    int (*unmap)(uint64_t addr, uint64_t len);
    int (*protect)(uint64_t addr, uint64_t len, unsigned prot);
    int (*query)(uint64_t va, struct c2o_vminfo *info);
    int (*copy_from_user)(void *dst, uint64_t src, uint64_t len);
    int (*copy_to_user)(uint64_t dst, const void *src, uint64_t len);
    void *(*alloc)(size_t n);
    void (*free)(void *p);
};

/* One allocation, as Windows counts them: a reservation made by
 * NtAllocateVirtualMemory, or a mapped image (the program, ntdll, DLLs). */
struct nt_alloc {
    uint64_t base, size;
    uint32_t type;                    /* NT_MEM_PRIVATE or NT_MEM_IMAGE */
    uint32_t protect;                 /* the protection asked for at reservation */
    uint32_t pinned;                  /* the program and ntdll: never unmapped by a call */
    uint32_t pad;
};

/* A process's allocations, sorted by base, never overlapping. */
#define NT_ALLOC_MAX 65536
struct nt_vm {
    struct nt_alloc *a;
    uint32_t n, cap;
};

/* MEMORY_BASIC_INFORMATION (64-bit): 48 bytes. */
struct nt_mbi {
    uint64_t base_address;            /* 0x00 */
    uint64_t allocation_base;         /* 0x08 */
    uint32_t allocation_protect;      /* 0x10 */
    uint16_t partition_id, pad0;      /* 0x14 */
    uint64_t region_size;             /* 0x18 */
    uint32_t state;                   /* 0x20 */
    uint32_t protect;                 /* 0x24 */
    uint32_t type;                    /* 0x28 */
    uint32_t pad1;
};
_Static_assert(sizeof(struct nt_mbi) == 48, "MEMORY_BASIC_INFORMATION");
_Static_assert(offsetof(struct nt_mbi, region_size) == 0x18, "RegionSize");
_Static_assert(offsetof(struct nt_mbi, type) == 0x28, "Type");

/* Allocation list. add: 0, or -1 (no memory, the cap, an overlap). */
int nt_vm_add(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t base, uint64_t size, uint32_t type,
              uint32_t protect, uint32_t pinned);
const struct nt_alloc *nt_vm_find(const struct nt_vm *vm, uint64_t va);
void nt_vm_remove(struct nt_vm *vm, uint64_t base);
void nt_vm_clear(const struct nt_vm_ops *o, struct nt_vm *vm);

/* PAGE_* -> C2O_PROT_* (+ guard): 0, or NT_ST_INVALID_PAGE_PROTECTION
 * (no single base protection, W+X, write-copy, guard with no access). */
uint32_t nt_vm_prot(uint32_t page, unsigned *prot, int *guard);
/* C2O_PROT_* (+ guard) -> PAGE_*. */
uint32_t nt_vm_page(unsigned prot, int guard);

/* The calls. In/out values as the NT calls have them; the dispatcher
 * copies them from and to the program. */
uint32_t nt_vm_allocate(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t *base, uint64_t zero_bits,
                        uint64_t *size, uint32_t type, uint32_t protect);
uint32_t nt_vm_free(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t *base, uint64_t *size, uint32_t type);
uint32_t nt_vm_protect(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t *base, uint64_t *size, uint32_t newprot,
                       uint32_t *oldprot);
uint32_t nt_vm_query(const struct nt_vm_ops *o, const struct nt_vm *vm, uint64_t va, struct nt_mbi *out);

/* Map a DLL image (W2's private "map image" call). The file is open as
 * a C2O descriptor in the process; f reads it: f->size its length, and
 * f->read(ctx, off, user_dst, len) copies bytes into the process's memory
 * (0, or -1 on a short read or an error). The kernel reserves SizeOfImage
 * at the image's base (or, when that is taken and the image has
 * relocations, where it finds room, 64 KiB aligned), commits all of it,
 * reads the headers and every section's raw data straight from the file
 * into place, applies the base relocations one field at a time from a
 * kernel copy of the table, then sets each page's final protection
 * (headers and gaps read-only, sections as their flags say; never W+X, and
 * code becomes executable only through protect, which cleans the caches).
 * Only DLLs (IMAGE_FILE_DLL); the headers must fit in one page.
 * On success the image is an NT_MEM_IMAGE allocation and *base / *size say
 * where. On any error nothing is left mapped. */
struct nt_file {
    uint64_t size;
    void *ctx;
    int (*read)(void *ctx, uint64_t off, uint64_t user_dst, uint64_t len);
};
#define NT_RELOC_TABLE_MAX 0x400000u   /* 4 MiB: the kernel copies the table whole */
uint32_t nt_map_image(const struct nt_vm_ops *o, struct nt_vm *vm, const struct nt_file *f, uint64_t *base,
                      uint64_t *size);
/* Unmap an image the map call made (base = its base). */
uint32_t nt_unmap_image(const struct nt_vm_ops *o, struct nt_vm *vm, uint64_t base);
#endif
