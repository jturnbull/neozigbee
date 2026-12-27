#pragma once
#include "programme.h"

typedef struct {
    uint32_t flags;
    uint8_t grouping, reserved[3];
    uint32_t expires, hold_until;
    int16_t default_level, hold, override, second_override;
    uint32_t override_time;
    int16_t hold_override, level;
    uint8_t gap[0x3a];
    int16_t second_level;
    uint8_t unused[0x16];
    int16_t second_hold, second_hold_override;
    uint8_t padding[12];
    Period heating[7][6];
    Interval timers[7][4];
    uint8_t trailing[10];  // Includes the two report words at 0x19c and 0x1a0.
} Settings;

typedef struct {
    uint32_t flags;
    uint8_t mode, reserved[4], heat_row, heat_slot, timer_row, timer_slot, pad;
    int16_t current, second, next;
    uint32_t previous_time, next_time;
    uint8_t active, unused[39], preheat, gap, hour, minute, second_of_minute, day;
} Runtime;

int primary_target(const Settings *s, const Runtime *r);
int secondary_target(const Settings *s, const Runtime *r);
