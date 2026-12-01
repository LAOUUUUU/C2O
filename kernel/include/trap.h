/* What the exception vectors save: every general register plus the state
 * needed to return. Layout is shared with vectors.S. */
#ifndef C2O_TRAP_H
#define C2O_TRAP_H
#include <stdint.h>

struct trap_frame {
    uint64_t x[31];      /* x0-x30, offsets 0-240 */
    uint64_t sp_el0;     /* 248 */
    uint64_t elr;        /* 256 */
    uint64_t spsr;       /* 264 */
    uint64_t esr;        /* 272 */
    uint64_t far;        /* 280 */
};                       /* 288 bytes, a multiple of 16 */

_Static_assert(sizeof(struct trap_frame) == 288, "vectors.S assumes 288");

/* ESR_EL1 exception classes (Arm ARM D23.2.41). */
#define EC_UNKNOWN      0x00
#define EC_SVC64        0x15
#define EC_FPAC         0x1c   /* a failed AUT* with FEAT_FPAC */
#define EC_IABT_LOWER   0x20
#define EC_IABT_SAME    0x21
#define EC_PC_ALIGN     0x22
#define EC_DABT_LOWER   0x24
#define EC_DABT_SAME    0x25
#define EC_SP_ALIGN     0x26
#define EC_SERROR       0x2f
#define EC_BRK64        0x3c

void trap_entry(struct trap_frame *f, uint64_t vector);
__attribute__((noreturn)) void trap_overflow(struct trap_frame *f, uint64_t vector, uint64_t old_sp);
#endif
