# The window protocol, c2o-win (G8)

How a program and the window server talk. The messages themselves, with
every field and limit, are in
[win_proto.h](../../user/lib/win/win_proto.h); this page says how they work
together. Why it looks like this: [decision 030](../decisions/030-window-protocol.md).
The window server is being built in steps:
[window-server.md](window-server.md) says what it does so far.

## The connection
1. The program makes a channel, writes `HELLO` into it (the versions it speaks
   and, if a launcher gave it one, an activation token), and then sends the
   server the other end. A connection without a `HELLO` waiting is closed.
2. The server answers `WELCOME` (the version chosen, the limits, a read-only
   state page), then `SETTINGS` and one `OUTPUT` for each screen.
3. `SYNC` and `DONE` mark a point: everything before it has been handled.
4. `PING` must be answered within 5 s, from the thread that handles events;
   otherwise the program's windows are shown as not responding. It comes after
   input, at most once a second.
5. After `FATAL`, or when either end closes, everything the program had is
   gone.

Each side sends only what the agreed version has. A program that still gets
an event it doesn't know skips it, as a safety net; events added later carry
no descriptor, so nothing is lost. `HELLO` is read before a version is agreed,
so the server ignores the fixed bytes it doesn't know there, and nowhere
else.

One channel message is a packet of records, handled whole: a program puts all
the changes of one frame in one packet.

## Drawing
```
POOL_CREATE + fd    shared memory the program made
BUFFER_CREATE       a picture inside it
ATTACH, DAMAGE, OPAQUE, INPUT_AREA, GLASS      the surface's next state
COMMIT              makes it current, all at once
```
- **Buffers:** from the `COMMIT` that attached it until its `BUFFER_RELEASE`,
  a buffer belongs to the server. Two are enough: draw in one while the server
  shows the other.
- **`BUFFER_RELEASE` comes once no surface shows the buffer, has it attached for
  its next commit, or has it as its mask or cursor.** One release, however often
  it was committed and on however many surfaces. Committing the buffer that is
  already shown releases nothing.
- **Destroying:** a pool's buffers stay usable, and until the last of them is
  destroyed the pool counts against the limits. A destroyed buffer leaves every
  surface at once, without a release. A destroyed surface takes the popups and
  subs on it along; windows it owns stay, without an owner.
- **Gone or never made:** the server knows only the highest id of each kind. A
  request about a lower one that isn't there does nothing; what is made of or on
  something gone is gone from the start.
- **`DAMAGE` is believed.** Say `all` when the buffer has another size or format, or
  is laid out differently (`scale`, `src`, `dst`). A new buffer without any `DAMAGE`
  counts as all new.
- **`OPAQUE`** says where nothing shows through; alpha isn't looked at there. The
  server may use only the first 4 rectangles, so put the large ones first.
- **Many windows:** what is drawn has limits that all programs share. With many
  windows on the screen, a few dozen or less if other programs have many too, or with several
  screens' worth of see-through ones, a program may find its lowest not drawn. Say
  what is opaque.
- **Pace:** ask with `FRAME`; draw when `FRAME_DRAW` comes. `FRAME_SHOWN` says
  when it was shown, or that it never was: a newer one replaced it, or nothing of the
  surface is on the screen. Requests are answered in the order they were made. Each has its
  own `FRAME_SHOWN`, but one `FRAME_DRAW` can stand for earlier ones of the surface
  that were still waiting to be sent: its token is the newest.
- **Glass** is only named: the server draws the material and colours the text
  and icons given in the mask, so they stay readable.
- **Sub-surfaces:** their place and order (`SUB_PLACE`) apply with the parent's
  commit, their content with their own. Put both in one packet and they show
  together: the server draws nothing in the middle of a packet.

## Windows
- **Every change of size** goes the same way, whoever wants it:
  `CONFIGURE` (server) → draw at that size → `COMMIT` naming its serial. The
  serials of `CONFIGURE` are counted for each surface alone; one that wasn't
  sent to it, or is older than its last answer, says nothing. The
  program may commit another size (a terminal rounds to whole cells); while
  the user resizes, the edge opposite the one being dragged stays put.
- `WINDOW_PLACE`, `WINDOW_STATE` and `WINDOW_SET` ask; the next `CONFIGURE`
  says what was granted. `PLACE_WAIT` moves the window together with the
  content that fits it.
- **Frames** are the server's. `MERGED` lets content reach under the title;
  `WINDOW_AREAS` marks which parts drag the window or act as its buttons.
  `NONE` has no shadow, no rounding and no buttons.
- **Moving and resizing** start with `WINDOW_DRAG` on a button press. The
  server takes the pointer (`CAPTURE_LOST`), and the state `MOVING` or
  `RESIZING` lasts until the button is up.
- **Owned windows** stay above their owner; `WINDOW_OWNER` changes the owner
  later and can make them move with it.
- **Focus:** a new window takes the keyboard after recent input to its
  program, or with an activation token, unless it says `NO_ACTIVATE`.
- **Closing:** `CLOSE` is a question. The program decides.

## Popups and menus
- `POPUP_PLACE` puts a popup next to a rectangle of its parent; the server
  flips, slides or shrinks it to stay on the screen. With `GRAB`, a press
  outside ends it (`POPUP_DONE`).
- `MENU` publishes a program's menus for the top bar. `MENU_OPENING` comes
  before a submenu is shown, so the program can update it; `MENU_CHOSEN` names
  the line.

## Input
- Events go to the surface under the pointer, or to the one holding the
  pointer (a held button, `POINTER_CAPTURE`), and keys to the window with the
  keyboard. Focus out means every key counts as up.
- **Serials** number the input a program got. Requests that need the user's
  doing (a grab, a drag, the clipboard, activation) name one; a stale one is
  ignored.
- **Keys** carry a position, the text they type with the user's layout, and
  characters for shortcuts. The server repeats them.
- **Input methods:** while `TEXT_STATE` names a purpose, a key is either used
  by the input method (`TEXT_PREEDIT`, `TEXT_COMMIT`) or comes as `KEY`, never
  both.
- **The state page** answers "where is the pointer, which keys are down"
  without a message, and only about the program's own business.

## Clipboard, drag and drop
- Each read is a transfer with the reader's number; the owner sees the
  server's own number for it, and the server maps the two.
- An offer lists types; its data is asked for only when wanted. The reader
  sends `OFFER_READ` with a pipe; the owner gets `OFFER_SEND`, writes, closes
  and says `OFFER_SENT`; the reader gets `OFFER_READY` (complete, or failed).
- A drag shows an icon surface. The target answers each `DROP_OVER` with
  `DROP_STATUS`, and after `DROP` reads the data and says `DROP_DONE`. The
  source follows along through `DROP_RESULT`.
- The clipboard is readable only by the program with the keyboard. When its
  owner ends, its offer goes too (keeping it is planned).

## What the server protects
| Danger | Rule |
|---|---|
| Stealing the keyboard | activation needs recent input or a token |
| A see-through window catching clicks | one that catches clicks is always faintly visible |
| Covering the screen | not the shell's areas; floating only while active; full screen needs keyboard, shell ends it |
| Watching other programs | own windows only; serials count per connection; the state page shows nothing else |
| Another process using the channel | every packet's sender is checked |
| Filling the server up | limits on everything; a full queue joins moves, then disconnects |
| A broken packet | read through before any of it is acted on |

## What the codec checks
[win_codec.h](../../user/lib/win/win_codec.h) is the one encoder and decoder;
[win_codec.c](../../user/lib/win/win_codec.c) holds its table. From one record
alone it checks: sizes, padding and limits; that each id is in the right
side's range (0 only where "none" makes sense); enums and flags; that no size
is negative and every scale is in range; text as UTF-8, with positions between
characters and in order; and the rules written at each struct in
`win_proto.h`.

The server calls `win_check_packet` first, which reads the whole packet
through, descriptors counted: a packet with a broken record does nothing at
all. Then it walks the records with `win_next`. What only the handling shows
(an object that was never made) ends the connection where it is met.

The server checks what needs more than the record: that an object exists or
may have existed, ids going up, `HELLO` once, the limits per program, a pool
against its object's size, a buffer against its pool (`win_buffer_fits`), the
type index of `OFFER_READ` against the offer's types, circles of owners,
transfer numbers in use, serials, and positions in a text it doesn't have
(`del_before`, `del_after`).

## Not in version 1
Screen capture, enumerating other programs' windows, the shell's and input
methods' own messages (ranges reserved), the accessibility tree, keymaps for
programs that translate keys themselves, touch and gestures, window geometry
for programs that draw their own shadows, a clipboard that outlives its owner.
