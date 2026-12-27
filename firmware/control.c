// Offline v35 preheat and temperature history. Times are in seconds.
// wall is the calendar clock, now is the independent elapsed-time counter.
#include "control.h"
#include "temperature_units.h"

// 0x0801bf6a, 0x0801bf9c
void reset_extremes(Control *c) {
    c->previous_low = c->previous_high = c->low = c->high = MISSING;
    c->day = c->wall / 86400;
    c->dirty |= 0x20;
}

void roll_extremes(Control *c) {
    unsigned today = c->wall / 86400;
    if (today == c->day) return;
    if (today != c->day + 1u) {
        reset_extremes(c);
        return;
    }
    c->previous_low = c->low;
    c->previous_high = c->high;
    c->low = c->high = MISSING;
    c->day = today;
    c->dirty |= 0x20;
}

// 0x0801c04a and 0x0801c024. An equal peak keeps its old date.
void clear_peak(Control *c) {
    c->peak = 0;
    c->peak_day = c->wall / 86400;
    c->pending = 1;
}

void set_peak(Control *c, uint16_t rate) {
    if (c->peak == rate) return;
    c->peak = rate;
    c->peak_day = c->wall / 86400;
    c->pending = 1;
}

// 0x0801c06c
void set_estimate(Control *c, uint16_t rate) {
    if (c->estimate == rate) return;
    c->estimate = rate;
    c->dirty |= 0x10;
}

// 0x0801c086. Rates are seconds per degree Celsius. Move halfway
// towards a slower observation, or halfway down to the recent maximum.
void learn_rate(Control *c, uint16_t rate) {
    unsigned today = c->wall / 86400;
    if (c->peak_day != today || rate > c->peak) set_peak(c, rate);
    if (rate > c->estimate) {
        set_estimate(c, c->estimate + (rate - c->estimate) / 2);
        return;
    }
    unsigned highest = c->peak_day == today ? c->peak : 0;
    for (unsigned i = 0; i < 7; i++) {
        DailyRate h = c->history[i];
        if (today > h.day && today - h.day <= 7 && highest < h.rate)
            highest = h.rate;
    }
    if (highest < c->estimate)
        set_estimate(c, c->estimate - (c->estimate - highest) / 2);
}

// 0x0801d534. Timestamp subtraction and scaling wrap at 32 bits.
void measure_rate(Control *c, int reading) {
    uint32_t elapsed = c->now - c->since;
    if (reading == MISSING || c->initial == MISSING ||
        reading <= c->initial || elapsed < 60) return;
    uint32_t rate = elapsed * 90u / (reading - c->initial);
    learn_rate(c, rate < 60 ? 60 : rate > 5940 ? 5940 : rate);
}

// 0x0801c998 and 0x0801c9c0
void raise_control(Control *c, uint32_t mask) {
    if (c->flags & mask) return;
    c->flags |= mask;
    if (mask == 8) c->started = c->now;
    c->dirty |= 0x40;
}

void lower_control(Control *c, uint32_t mask) {
    if (!(c->flags & mask)) return;
    c->flags &= ~mask;
    if (mask == 8) c->stopped = c->now;
    c->dirty |= 0x40;
}

// 0x0801d4f2, supplied with the result of live_reading.
void stop_preheat(Control *c, int reading) {
    if (c->state != 1 && c->state != 3) return;
    if (c->state == 1 && reading >= c->target) measure_rate(c, reading);
    lower_control(c, 1);
    c->state = 2;
}

// 0x0801b98e and the branch with settings bit 6 clear at 0x0801d604.
int timer_demand(Control *c) {
    return timer_demand_for_mode(c->mode, c->settings, c->timer);
}

void timer_control(Control *c) {
    lower_control(c, 0x30007);
    if (timer_demand(c)) {
        raise_control(c, 16);
        raise_control(c, 8);
    } else {
        lower_control(c, 16);
        lower_control(c, 8);
    }
}

// 0x0801beee, 0x0801bf0c and 0x0801bf2a. Test for missing *after*
// whole-degree rounding, even for the sentinel supplied by live_reading.
int round_display(int raw, int fahrenheit, int tenths); // tempmath.c

void set_low(Control *c, int reading) {
    if (c->low == reading) return;
    c->low = reading;
    c->dirty |= 0x20;
}

void set_high(Control *c, int reading) {
    if (c->high == reading) return;
    c->high = reading;
    c->dirty |= 0x20;
}

void record_extremes(Control *c, int reading) {
    int value = round_display(reading, (c->settings >> 5) & 1, 0);
    if (value == MISSING) return;
    if (c->low == MISSING || value < c->low) set_low(c, value);
    if (c->high == MISSING || value > c->high) set_high(c, value);
}
