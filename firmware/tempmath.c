// Offline reconstruction of v35 temperature arithmetic. Temperatures use the
// common internal scale. Differences have no Celsius origin adjustment.
#include <stdint.h>

#include "temperature_units.h"

int round_display(int raw, int fahrenheit, int tenths) {
    int origin = fahrenheit ? 0 : ORIGIN;
    int x = (int16_t)(raw - origin);
    int step = scale(fahrenheit) / (tenths ? 10 : 1);
    int rounded = (x + (x > 0 ? step / 2 : -step / 2)) / step;
    return (int16_t)(origin + step * rounded);
}

// 0x080233c4. The low nibble controls rounding. Bit 7 selects a difference.
int quantise(int raw, int divisor, int flags, int fahrenheit) {
    if (raw == MISSING || divisor <= 0 || divisor > scale(fahrenheit)) return MISSING;
    int step = scale(fahrenheit) / divisor;
    int origin = (fahrenheit || (flags & 128)) ? 0 : ORIGIN;
    int x = raw - origin;
    switch (flags & 15) {
        case 0: x += (x < 0 ? -step : step) / 2; break;
        case 2: x += x < 0 ? 1 - step : step - 1; break;
        case 3: if (x < 0) x -= step - 1; break;
        case 4: if (x > 0) x += step - 1; break;
    }
    int result = origin + x / step * step;
    return result > 32766 ? 32766 : result < -32766 ? -32766 : result;
}

#include "tempmath.h"

typedef struct {
    uint8_t field, flags, divisor;
    int16_t low_f, high_f, low_c, high_c;
} Range;

// Ten nonempty rows found in v35 initialised RAM at 0x200019d4.
static const Range ranges[] = {
    {2,0,2,2050,4750,2050,4750}, {4,0,2,2050,3150,2050,3130},
    {6,0,2,2050,4750,2050,4750}, {14,0,2,3200,4750,3220,4750},
    {8,0,2,3200,4750,3220,4750}, {10,0,2,3400,4975,3400,5650},
    {34,128,1,50,300,45,270}, {36,128,1,0,900,0,900},
    {12,0,10,0,4995,1600,4995}, {38,128,1,150,900,180,900}
};

static int reference(int field, const Context *ctx) {
    switch (field) {
        case 3: return ctx->ref3;
        case 5: return ctx->ref5;
        case 7: return ctx->ref7;
        case 9: return ctx->ref9;
        case 15: return ctx->ref15;
        default: return MISSING;
    }
}

// 0x080234c8 plus the increment/decrement handlers. direction is -1, 0 or +1.
int field_value(int field, int value, int fahrenheit, int strict,
                int direction, const Context *ctx) {
    const Range *r = 0;
    for (unsigned i = 0; i < sizeof ranges / sizeof ranges[0]; ++i)
        if ((field & ~1) == ranges[i].field) r = &ranges[i];
    if (!r) return MISSING;
    int lo = fahrenheit ? r->low_f : r->low_c;
    int hi = fahrenheit ? r->high_f : r->high_c;
    int span = ctx->span;
    int ref = reference(field, ctx);
    if (direction) {
        strict = 1;
        if (value == MISSING) {
            if (r->field != 4) return MISSING;
            value = direction > 0 ? lo : hi;
            if (direction < 0 && field == 5 && span && ref == MISSING)
                value = (int16_t)(lo + span);
        } else {
            value = (int16_t)(value + direction * (scale(fahrenheit) / r->divisor));
            value = quantise(value, r->divisor, r->flags | (direction > 0 ? 3 : 4), fahrenheit);
        }
    }
    if (value == MISSING) return MISSING;
    if (!fahrenheit && (r->field == 2 || r->field == 6) && ctx->mode && ctx->mode != 3)
        hi = 8800;
    if (span > 0) {
        if (field == 5) strict = ref == MISSING;
        if (ref != MISSING) {
            if (lo < ref - span) lo = ref - span;
            if (hi > ref + span) hi = ref + span;
        } else if (field == 3 || field == 5 || field == 7) {
            if (hi > lo + span) hi = lo + span;
        } else if (field == 9 || field == 15) {
            if (lo < hi - span) lo = hi - span;
        }
    }
    if (value == lo || value == hi) return value;
    value = quantise(value, r->divisor, r->flags, fahrenheit);
    if (strict && r->field == 4 && (value < lo || value > hi)) return MISSING;
    if (value < lo) value = lo;
    if (value > hi) value = hi;
    return value;
}
