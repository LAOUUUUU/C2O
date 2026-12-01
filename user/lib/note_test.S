/* "This program speaks the kernel's test personality." */
#include "c2o_abi.h"
.section .note.c2o, "a", %note
.balign 4
.long   4
.long   5                       /* "test\0" */
.long   C2O_NOTE_PERSONALITY
.asciz  "C2O"
.asciz  "test"
.balign 4
