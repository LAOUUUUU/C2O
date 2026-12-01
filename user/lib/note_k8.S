/* "This program speaks the k8test personality" (the K8 boot tests' module). */
#include "c2o_abi.h"
.section .note.c2o, "a", %note
.balign 4
.long   4                       /* owner size: "C2O\0" */
.long   7                       /* description size: "k8test\0" */
.long   C2O_NOTE_PERSONALITY
.asciz  "C2O"
.asciz  "k8test"
.balign 4
