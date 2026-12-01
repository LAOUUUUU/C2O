/* Personalities: the system call ABI a process speaks. Each process carries
 * one, chosen by the binary loader at exec (from the program's ELF note),
 * and every SVC it makes goes to that personality's table. The SVC
 * immediate must match the personality's gate, or the process is killed
 * (it is running code built for another ABI). */
#ifndef C2O_PERSONALITY_H
#define C2O_PERSONALITY_H
#include <stdint.h>

struct trap_frame;

struct personality {
    const char *name;
    uint16_t svc_imm;          /* the immediate in `svc #imm` */
    uint8_t nr_reg;            /* which x register holds the call number */
    /* Run the call in f (number in f->x[nr_reg]); results go into f. */
    void (*dispatch)(struct trap_frame *f);
};

#define PERSONALITY_MAX 8

/* 0, or -1 if full, incomplete, or its name or gate is taken. */
int personality_register(const struct personality *p);
const struct personality *personality_find(const char *name);
void personality_reset(void);   /* tests */

extern const struct personality native_personality;   /* "c2o", svc #0xC2, x8 */
extern const struct personality test_personality;     /* "test", svc #0x7E, x16 */
/* K7: a personality found with a use held (a process keeps one for its
 * life, so the module that owns it can't unload), and removal: 0,
 * REG_ENOENT, or REG_EBUSY while used. */
const struct personality *personality_get(const char *name);
void personality_put(const struct personality *p);
int personality_unregister(const struct personality *p);
#endif
