/* What only the parts that touch the system share: sys.c and server.c.
 * /bin/desk starts the server with these descriptors and no others. Our own
 * code. */
#ifndef C2O_WS_SYS_H
#define C2O_WS_SYS_H
#include "ws.h"

#define LIFE_FD    0           /* a pipe whose other end only desk holds: when it closes, we end */
                               /* 1, 2: the log, only to write */
#define CONNECT_FD 3           /* the way in: programs send one end of their channel here */
#define SCREEN_FD  4           /* /dev/display0 */
#define INPUT_FD   5           /* from here on, without a gap: the input devices (from G9.4; ws_sys.inputs in sys.c
                                * finds them, nobody else has to know) */

#define BY_KEYBOARD 4          /* our status when the user ended the desktop by the keyboard: desk knows it */
extern const struct ws_sys ws_system;
void sys_give_back(void);      /* the screen and the inputs, to the console: nothing uses them any more */
#endif
