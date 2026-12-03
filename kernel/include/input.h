/* Kernel input (G3): one event format for every input device (virtio-input
 * now; USB HID with G-utm), one kernel queue, the lock keys and their LEDs.
 * Key and axis codes use the numbering the virtio specification's input
 * device carries (section 5.8 defers to the evdev event codes): a key code
 * names a key position, not a character; layouts come later in user space.
 * Absolute axes are scaled to 0..INPUT_ABS_MAX whatever the device's range.
 * See docs/modules/display.md. Our own code. */
#ifndef C2O_INPUT_H
#define C2O_INPUT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

struct input_event {
    uint64_t time_ns;      /* monotonic, from the generic counter */
    uint16_t device;       /* input_device_info index */
    uint16_t type;         /* INPUT_SYNC, INPUT_KEY, INPUT_REL, INPUT_ABS */
    uint16_t code;
    uint16_t flags;        /* INPUT_F_DROPPED on a SYNC: events were lost before it */
    int32_t value;         /* key: 0 up, 1 down, 2 repeat; rel: delta; abs: 0..INPUT_ABS_MAX */
    uint32_t reserved;
};

enum { INPUT_SYNC = 0, INPUT_KEY = 1, INPUT_REL = 2, INPUT_ABS = 3 };
#define INPUT_F_DROPPED 1
#define INPUT_ABS_MAX 65535

/* Keys (positions), a subset of the codes in use; the rest pass through. */
enum {
    KEY_ESC = 1, KEY_1 = 2, KEY_0 = 11, KEY_BACKSPACE = 14, KEY_TAB = 15, KEY_Q = 16, KEY_ENTER = 28,
    KEY_LEFTCTRL = 29, KEY_A = 30, KEY_LEFTSHIFT = 42, KEY_Z = 44, KEY_RIGHTSHIFT = 54, KEY_LEFTALT = 56,
    KEY_SPACE = 57, KEY_CAPSLOCK = 58, KEY_F1 = 59, KEY_NUMLOCK = 69, KEY_SCROLLLOCK = 70,
    KEY_RIGHTCTRL = 97, KEY_RIGHTALT = 100, KEY_UP = 103, KEY_LEFT = 105, KEY_RIGHT = 106,
    KEY_DOWN = 108, KEY_LEFTMETA = 125, KEY_RIGHTMETA = 126,
    BTN_LEFT = 0x110, BTN_RIGHT = 0x111, BTN_MIDDLE = 0x112, BTN_SIDE = 0x113, BTN_EXTRA = 0x114,
    BTN_TOUCH = 0x14a,
    INPUT_KEY_MAX = 0x2ff
};
enum { REL_X = 0, REL_Y = 1, REL_HWHEEL = 6, REL_WHEEL = 8, REL_WHEEL_HI_RES = 11, REL_HWHEEL_HI_RES = 12 };
enum { ABS_X = 0, ABS_Y = 1 };
enum { SYN_REPORT = 0 };

/* Lock keys and LEDs (bits). */
#define INPUT_LED_NUM 1u
#define INPUT_LED_CAPS 2u
#define INPUT_LED_SCROLL 4u

#define INPUT_KIND_KEYBOARD 1u
#define INPUT_KIND_MOUSE 2u     /* relative pointer */
#define INPUT_KIND_TABLET 4u    /* absolute pointer */
#define INPUT_MAX_DEVICES 16
#define INPUT_QUEUE 512         /* events the kernel queue holds */

struct input_device_info {
    char name[64];
    uint32_t kinds;
    int has_leds;
    uint16_t bus, vendor, product, version;
    int32_t abs_min[2], abs_max[2];   /* x, y as the device reports them */
};

/* ---- Pure parts (input_core.cpp; host-tested) ---- */
/* A device's raw event as the kernel event, or 0 to drop it (an event
 * type or code the kernel doesn't carry). info gives the abs ranges. */
int input_translate(const struct input_device_info *info, uint16_t type, uint16_t code, int32_t value,
                    struct input_event *out);
/* Which kinds a device is, from its supported-event bitmaps (bit n of
 * bitmap byte n/8): ev = event types, keys/rel/abs = codes. */
uint32_t input_classify(const uint8_t *ev, unsigned ev_len, const uint8_t *keys, unsigned keys_len,
                        const uint8_t *rel, unsigned rel_len, const uint8_t *abs, unsigned abs_len);
/* Lock-key state: the new LED bits after a key event. */
uint32_t input_lock_update(uint32_t leds, uint16_t code, int32_t value);

/* Modifier state (bits) kept from key events, for the console keymap. */
#define INPUT_MOD_LSHIFT 1u
#define INPUT_MOD_RSHIFT 2u
#define INPUT_MOD_LCTRL 4u
#define INPUT_MOD_RCTRL 8u
#define INPUT_MOD_LALT 16u
#define INPUT_MOD_RALT 32u
#define INPUT_MOD_SHIFT (INPUT_MOD_LSHIFT | INPUT_MOD_RSHIFT)
#define INPUT_MOD_CTRL (INPUT_MOD_LCTRL | INPUT_MOD_RCTRL)
#define INPUT_MOD_ALT (INPUT_MOD_LALT | INPUT_MOD_RALT)
/* The modifier bits after a key event. */
uint32_t input_mod_update(uint32_t mods, uint16_t code, int32_t value);
/* The console's keymap (US layout, G4): the byte a key press (or repeat)
 * types, or -1. Caps Lock shifts letters only; Num Lock turns the keypad
 * into digits; Ctrl with a letter gives its control code (Ctrl-C = 3);
 * Enter gives '\r' and Backspace DEL (0x7f), as a serial terminal sends. */
int input_key_char(uint16_t code, uint32_t mods, uint32_t leds);

/* A fixed ring of events. Full: new events are dropped and the next SYNC
 * that fits carries INPUT_F_DROPPED, so a reader knows to resync. */
struct input_ring {
    struct input_event ev[INPUT_QUEUE];
    uint32_t head, tail;            /* tail - head = events held */
    uint32_t dropped;               /* events dropped since start */
    int lost;                       /* drops since the last delivered SYNC */
};
void input_ring_init(struct input_ring *r);
int input_ring_push(struct input_ring *r, const struct input_event *e);   /* 1 kept, 0 dropped */
int input_ring_pop(struct input_ring *r, struct input_event *e);          /* 1 or 0 */

/* ---- The kernel side (input.cpp) ---- */
struct fdt;
/* Boot: start every virtio-input device; runs c2o.test=input-*. */
void input_init(const struct fdt *f);
/* Drivers: register a device (0..INPUT_MAX_DEVICES-1, or -1); set_leds
 * may be 0 (no LEDs). Called at boot, before events flow. */
int input_register(const struct input_device_info *info, void (*set_leds)(void *ctx, uint32_t leds), void *ctx);
/* A raw device event, from the driver's interrupt handler. */
void input_report(int device, uint16_t type, uint16_t code, int32_t value);
int input_device_count(void);
int input_device_get(int i, struct input_device_info *out);
/* Up to max events from the kernel queue; blocks for the first one unless
 * nonblock. Threads only. */
int input_read(struct input_event *ev, int max, int nonblock);
uint32_t input_leds(void);
uint32_t input_dropped(void);
/* G5: a program owns device i (/dev/input/N, devdisplay.cpp). Its events
 * then go only to the owner's ring (not the kernel queue, and keys don't
 * type into the console) until input_release. 0, -1 (no such device, or
 * already owned) or -2 (no memory). Threads only. */
int input_acquire(int i);
void input_release(int i);
/* Up to max events of owned device i; blocks for the first one unless
 * nonblock. The count, or C2O_EINTR (a signal or a kill came), or
 * C2O_EINVAL if i isn't owned. */
int input_owner_read(int i, struct input_event *ev, int max, int nonblock);
/* K11b: 1 if events of owned device i are queued; *q moves when one comes. */
struct waitq;
int input_owner_ready(int i, struct waitq **q);

#ifdef __cplusplus
}
#endif
#endif
