/* "This program speaks the pktest personality" (a K7 test pack's). */
#include "c2o_abi.h"
.section .note.c2o, "a", %note
.balign 4
.long   4
.long   7                       /* "pktest\0" */
.long   C2O_NOTE_PERSONALITY
.asciz  "C2O"
.asciz  "pktest"
.balign 4
