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
