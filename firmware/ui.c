// Higher-level LCD and text formatting in neoStat v35. No hardware access.
#include "display.h"

// 0x08023fd2. The seventh position uses a dedicated icon.
void ui_position(Display *d, unsigned enabled, unsigned index) {
    int icon = enabled && index == 6;
    int digit = enabled && index < 6;
    display_icon(d, 19, icon, 0);
    display_icon(d, 19, icon, 1);
    display_digit(d, 27, digit ? index + 1 : 0, digit ? 2 : 0);
    display_digit(d, 27, digit, 1);
}

// Table at 0x08024318. Index 5 selects icon 0, which is not cleared.
static const uint8_t indicators[] = {22, 16, 17, 18, 19, 0};

// 0x0802401e
void ui_indicator(Display *d, unsigned index) {
    for (unsigned i = 0; i < 5; ++i)
        display_icon(d, indicators[i], i == index, 0);
    if (index == 5) display_icon(d, indicators[5], 1, 0);
}

// 0x08024042
void ui_indicators(Display *d, unsigned bits, unsigned index) {
    for (unsigned i = 0; i < 5; ++i) {
        display_icon(d, indicators[i], bits & (1u << i), 0);
        display_icon(d, indicators[i], i == index, 1);
    }
}

// 0x08024080
void ui_mode(Display *d, unsigned mode) {
    display_icon(d, 24, mode == 1, 0);
    display_icon(d, 32, mode == 2, 0);
}

// 0x080240a2 and 0x080240f2. Decimal slot 10 has no room for tens.
void ui_number(Display *d, uint8_t value, unsigned slot, int pad, int hexadecimal) {
    unsigned base = hexadecimal ? 16 : 10;
    if (hexadecimal || slot != 10) {
        display_digit(d, slot, value / base, pad || value >= base ? 2 : 0);
        slot += 2;
    }
    display_digit(d, slot, value % base, 2);
}

// 0x0802411e, 0x0802413c and 0x0802414c
void ui_pair(Display *d, unsigned first, unsigned action) {
    display_icon(d, 54, action == 0 || (action == 2 && first), 0);
    display_icon(d, 55, action == 0 || (action == 2 && !first), 0);
    if (action == 0) display_icon(d, first ? 54 : 55, 1, 1);
}

// 0x08024168 and 0x080241b8
void ui_clear_time(Display *d, int clear_days) {
    display_icon(d, 88, 0, 0);
    display_icon(d, 75, 0, 0);
    for (unsigned slot = 14; slot <= 20; slot += 2) {
        display_digit(d, slot, 0, 0);
        display_digit(d, slot, 0, 1);
    }
    if (clear_days) {
        display_icon(d, 89, 0, 0);
        display_icon(d, 83, 0, 0);
        display_icon(d, 67, 0, 0);
        display_days(d, 0, 0, 0, 0);
        display_days(d, 0, 0, 0, 1);
    }
}

// 0x080241de, 0x080241fa and 0x08024202. Reset leaves the old text intact.
void ui_append(uint8_t text[65], uint8_t *length, uint8_t ch) {
    if (*length >= 64) return;
    text[(*length)++] = ch;
    text[*length] = 0;
}

void ui_reset(uint8_t *length) {
    *length = 0;
}

void ui_hex(uint8_t text[65], uint8_t *length, uint32_t value, unsigned width) {
    if (width > 8) return;
    while (width) {
        unsigned digit = (value >> (4 * --width)) & 15;
        ui_append(text, length, "0123456789ABCDEF"[digit]);
    }
}

// 0x0802422c, excluding diagnostic output. Segment patterns at 0x08024320.
static void field(Display *d, const uint8_t *s, unsigned slot, unsigned count) {
    static const uint8_t font[91] = {
        0,0,68,0,0,0,0,4,89,15,0,0,3,32,0,52,
        95,6,61,47,102,107,123,14,127,111,0,0,0,40,0,99,
        0,126,115,49,55,121,120,91,118,16,23,0,81,0,94,51,
        124,110,88,107,113,87,0,0,0,103,61,89,52,15,76,1,
        4,126,115,49,55,125,120,91,114,16,7,0,81,0,50,51,
        124,110,48,107,113,19,0,0,0,103,61
    };
    for (unsigned i = 0; i < count; ++i) {
        unsigned ch = *s;
        if (ch) ++s;
        unsigned bits = ch >= 32 && ch <= 122 ? font[ch - 32] : 0;
        display_digit(d, slot + 2 * i, bits, 0);
    }
}

void ui_text(Display *d, const uint8_t *top, const uint8_t *bottom) {
    field(d, top, 6, 3);
    field(d, bottom, 14, 4);
}
