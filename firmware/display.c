// Offline model of neoStat v35's LCD RAM and menu navigation.
// Addresses in comments identify the corresponding archived Thumb entry points.
// No LCD bus, peripheral I/O or device actions.
#include "display.h"

typedef struct { uint16_t enabled, selected; } Menu;

// 0x08023d58, 0x08023d64, 0x08023d82 and 0x08023f0a
void display_reset(Display *d, int action) {
    if (action != 3) {
        for (unsigned i = 0; i < 15; ++i) {
            d->mask[i] = 255;
            if (action != 2) d->pixels[i] = action ? 255 : 0;
        }
    }
    if (action == 2) return;
    d->mode = 0;
    d->dirty = 1;
}

// 0x08023d8e packs a seven-segment glyph around neighbouring icons.
static void glyph(uint8_t *target, unsigned slot, uint8_t bits) {
    uint8_t *p = target + slot / 2;
    if (slot < 14) {
        p[0] = (p[0] & 0x80) | bits;
    } else if (slot < 27) {
        p[0] = (p[0] & 0x10) | ((bits & 0x70) << 1) | (bits & 15);
    } else {
        p[0] = (p[0] & 0xf8) | ((bits >> 4) & 7);
        p[1] = (p[1] & 15) | (bits << 4);
    }
}

// 0x08023dd6, 0x08023dec and 0x08023e10
void display_digit(Display *d, unsigned slot, unsigned value, unsigned action) {
    static const uint8_t digits[16] = {
        95,6,61,47,102,107,123,14,127,111,126,115,89,55,121,120
    };
    if (slot > 27) return;
    if (action == 1) glyph(d->mask, slot, value ? 0 : 127);
    else glyph(d->pixels, slot, action == 0 ? value : value < 16 ? digits[value] : 32);
    d->dirty = 1;
}

// 0x08023ece, 0x08023ee8, 0x08023f18 and 0x08023f32
void display_icon(Display *d, unsigned icon, int on, int masked) {
    if (icon >= 120) return;
    uint8_t *p = (masked ? d->mask : d->pixels) + icon / 8;
    uint8_t bit = 128 >> (icon % 8);
    if (!!on != !!masked) *p |= bit;
    else *p &= ~bit;
    d->dirty = 1;
}

// 0x08023e1e and 0x08023e48 select an individual day.
// 0x08023e72 and 0x08023e9a select groups of five and two days.
void display_days(Display *d, unsigned first, unsigned last, int groups, int masked) {
    static const uint8_t icons[7] = {107,103,99,98,93,94,95};
    for (int i = 0; i < 7; ++i) {
        int on = groups ? (i < 5 ? first : last) : first == (unsigned)i + 1;
        display_icon(d, icons[i], on, masked);
    }
}

// 0x08023f54
void display_menu(Display *d, const Menu *m) {
    static const uint8_t icons[9] = {0,1,2,3,8,9,10,11,50};
    for (int i = 0; i < 9; ++i) {
        display_icon(d, icons[i], m->enabled & (1 << i), 0);
        display_icon(d, i == 8 ? 51 : icons[i] + 4, m->selected & (1 << i), 0);
    }
}

// 0x080243fc, 0x08024410, 0x0802443c, 0x08024470 and 0x080244a0.
// Navigation takes a nonempty nine-bit enabled mask and one selected bit.
void navigate(Display *d, Menu *m, int action, uint16_t enabled, uint16_t initial) {
    uint16_t bit = m->selected;
    if (action == 0) {
        m->enabled = enabled;
        if (!(bit & enabled)) bit = initial;
    } else if (action == 1 || action == 2) {
        for (int i = 0; i < 9; ++i) {
            if (action == 1) bit = bit == 256 ? 1 : bit << 1;
            else bit = bit == 1 ? 256 : bit >> 1;
            if (bit & m->enabled) break;
        }
    } else if (action == 3 && (bit & 15) && (m->enabled & 0x1f0)) {
        bit = 16;
        while (!(bit & m->enabled)) bit <<= 1;
    } else if (action == 4 && (bit & 0x1f0) && (m->enabled & 15)) {
        bit = 8;
        while (!(bit & m->enabled)) bit >>= 1;
    }
    m->selected = bit;
    display_menu(d, m);
}
