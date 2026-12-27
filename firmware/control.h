#pragma once
#include <stdint.h>

typedef struct {
    uint16_t day, rate;
} DailyRate;

typedef struct {
    uint32_t wall, now, dirty, flags, stopped, started, since;
    int16_t initial, target;
    uint16_t estimate, peak, peak_day;
    DailyRate history[7];
    int16_t low, high, previous_low, previous_high;
    uint16_t day;
    uint8_t state, pending, mode, timer;
    uint32_t settings;
} Control;

void raise_control(Control *c, uint32_t mask);
void lower_control(Control *c, uint32_t mask);
void stop_preheat(Control *c, int reading);

// 0x0801b98e. Both the schedule and the control model use this decision.
static inline int timer_demand_for_mode(uint8_t mode, uint32_t settings, uint8_t timer) {
    if (mode == 5) return (settings >> 9) & 1;
    return mode == 6 ? timer : 0;
}
