// Kernel input, pure parts (G3): raw device events to the kernel format,
// device kinds from the supported-event bitmaps, lock keys, the event ring.
// Raw events follow the virtio specification's section 5.8 (type, code,
// value with evdev numbering); the kernel format is ours (input.h). Built
// into the kernel and into tests/host/test_input.c. Our own code.
#include "input.h"

namespace {

bool bit(const uint8_t *map, unsigned len, unsigned n) { return map && n / 8 < len && (map[n / 8] >> (n % 8)) & 1; }

int32_t scale(int32_t v, int32_t min, int32_t max) {
    if (v <= min) return 0;
    if (v >= max) return INPUT_ABS_MAX;
    return static_cast<int32_t>((static_cast<int64_t>(v) - min) * INPUT_ABS_MAX / (static_cast<int64_t>(max) - min));
}

}  // namespace

extern "C" int input_translate(const struct input_device_info *info, uint16_t type, uint16_t code, int32_t value,
                               struct input_event *out) {
    input_event e = {};
    switch (type) {
    case 0:                                       // EV_SYN
        if (code != SYN_REPORT) return 0;
        e.type = INPUT_SYNC;
        break;
    case 1:                                       // EV_KEY
        if (code > INPUT_KEY_MAX || value < 0 || value > 2) return 0;
        e.type = INPUT_KEY;
        break;
    case 2:                                       // EV_REL
        if (code != REL_X && code != REL_Y && code != REL_WHEEL && code != REL_HWHEEL && code != REL_WHEEL_HI_RES &&
            code != REL_HWHEEL_HI_RES)
            return 0;
        e.type = INPUT_REL;
        break;
    case 3:                                       // EV_ABS
        if (code > ABS_Y || !info || info->abs_max[code] <= info->abs_min[code]) return 0;
        e.type = INPUT_ABS;
        value = scale(value, info->abs_min[code], info->abs_max[code]);
        break;
    default:                                      // EV_MSC, EV_LED echoes, ...: not carried
        return 0;
    }
    e.code = code;
    e.value = value;
    *out = e;
    return 1;
}

extern "C" uint32_t input_classify(const uint8_t *ev, unsigned ev_len, const uint8_t *keys, unsigned keys_len,
                                   const uint8_t *rel, unsigned rel_len, const uint8_t *abs, unsigned abs_len) {
    uint32_t k = 0;
    if (bit(ev, ev_len, 1) && bit(keys, keys_len, KEY_A)) k |= INPUT_KIND_KEYBOARD;
    if (bit(ev, ev_len, 2) && bit(rel, rel_len, REL_X) && bit(rel, rel_len, REL_Y)) k |= INPUT_KIND_MOUSE;
    if (bit(ev, ev_len, 3) && bit(abs, abs_len, ABS_X) && bit(abs, abs_len, ABS_Y)) k |= INPUT_KIND_TABLET;
    return k;
}

extern "C" uint32_t input_lock_update(uint32_t leds, uint16_t code, int32_t value) {
    if (value != 1) return leds;
    if (code == KEY_CAPSLOCK) return leds ^ INPUT_LED_CAPS;
    if (code == KEY_NUMLOCK) return leds ^ INPUT_LED_NUM;
    if (code == KEY_SCROLLLOCK) return leds ^ INPUT_LED_SCROLL;
    return leds;
}

extern "C" void input_ring_init(struct input_ring *r) {
    r->head = r->tail = 0;
    r->dropped = 0;
    r->lost = 0;
}

extern "C" int input_ring_push(struct input_ring *r, const struct input_event *e) {
    bool full = r->tail - r->head >= INPUT_QUEUE;
    if (full || (r->lost && e->type != INPUT_SYNC)) {
        r->lost = 1;
        r->dropped++;
        return 0;
    }
    input_event &slot = r->ev[r->tail % INPUT_QUEUE];
    slot = *e;
    if (e->type == INPUT_SYNC) {
        if (r->lost) slot.flags = static_cast<uint16_t>(slot.flags | INPUT_F_DROPPED);
        r->lost = 0;
    }
    r->tail++;
    return 1;
}

extern "C" int input_ring_pop(struct input_ring *r, struct input_event *e) {
    if (r->tail == r->head) return 0;
    *e = r->ev[r->head % INPUT_QUEUE];
    r->head++;
    return 1;
}

// ---- The console keymap (G4): US layout, keys by their virtio-input codes.
namespace {

// Codes 0-58: unshifted and shifted characters, 0 = none.
const char plain[59] = {
    0, 0x1b, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 0x7f, '\t',
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\r', 0,
    'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\',
    'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ', 0,
};
const char shifted[59] = {
    0, 0x1b, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', 0x7f, '\t',
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\r', 0,
    'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|',
    'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ', 0,
};
// The keypad, codes 71-83, with Num Lock (0 = only with Num Lock).
const char keypad_num[13] = { '7', '8', '9', '-', '4', '5', '6', '+', '1', '2', '3', '0', '.' };
const bool keypad_always[13] = { false, false, false, true, false, false, false, true, false, false, false, false,
                                 false };

}  // namespace

extern "C" uint32_t input_mod_update(uint32_t mods, uint16_t code, int32_t value) {
    uint32_t bit = code == KEY_LEFTSHIFT ? INPUT_MOD_LSHIFT : code == KEY_RIGHTSHIFT ? INPUT_MOD_RSHIFT
                 : code == KEY_LEFTCTRL ? INPUT_MOD_LCTRL : code == KEY_RIGHTCTRL ? INPUT_MOD_RCTRL
                 : code == KEY_LEFTALT ? INPUT_MOD_LALT : code == KEY_RIGHTALT ? INPUT_MOD_RALT : 0;
    if (!bit) return mods;
    return value ? mods | bit : mods & ~bit;
}

extern "C" int input_key_char(uint16_t code, uint32_t mods, uint32_t leds) {
    if (mods & INPUT_MOD_ALT) return -1;
    if (code >= 71 && code <= 83) {
        int i = code - 71;
        return keypad_always[i] || (leds & INPUT_LED_NUM) ? keypad_num[i] : -1;
    }
    if (code == 96) return '\r';                    // keypad Enter
    if (code == 98) return '/';                     // keypad slash
    if (code >= sizeof plain) return -1;
    char c = plain[code];
    if (!c) return -1;
    bool letter = c >= 'a' && c <= 'z';
    bool shift = (mods & INPUT_MOD_SHIFT) != 0;
    if (letter && (leds & INPUT_LED_CAPS)) shift = !shift;
    if (mods & INPUT_MOD_CTRL) return letter ? (c & 0x1f) : -1;
    return shift ? shifted[code] : c;
}
