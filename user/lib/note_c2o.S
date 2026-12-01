/* "This program speaks the native C2O personality." */
#include "c2o_abi.h"
.section .note.c2o, "a", %note
.balign 4
.long   4                       /* owner size: "C2O\0" */
.long   4                       /* description size: "c2o\0" */
.long   C2O_NOTE_PERSONALITY
.asciz  "C2O"
.asciz  "c2o"
