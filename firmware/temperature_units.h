#pragma once
#include <stdint.h>

enum { MISSING = 32767, ORIGIN = 1600 };

static inline int scale(int fahrenheit) { return fahrenheit ? 50 : 90; }

static inline int to_tenths(int value, int fahrenheit, int difference) {
    if (value == MISSING) return MISSING;
    int unit = scale(fahrenheit);
    int origin = (fahrenheit || difference) ? 0 : ORIGIN;
    // Deliberately asymmetric for negative readings in the original.
    return ((value - origin) * 10 + unit / 2) / unit;
}

static inline int from_tenths(int value, int fahrenheit, int difference) {
    int origin = (fahrenheit || difference) ? 0 : ORIGIN;
    return (int16_t)(origin + value * scale(fahrenheit) / 10);
}

static inline int unpack_half(int value, int fahrenheit, int difference) {
    if (value == 255) return MISSING;
    return from_tenths((value & 127) * 10 + ((value & 128) ? 5 : 0),
                       fahrenheit, difference);
}

static inline int pack_half(int raw, int fahrenheit) {
    int tenths = to_tenths(raw, fahrenheit, 0);
    if (tenths == MISSING) return 255;
    return (uint8_t)((tenths / 10) | (tenths % 10 >= 5 ? 128 : 0));
}
