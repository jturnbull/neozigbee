#pragma once
#include <stdint.h>

typedef struct {
    uint8_t selector, combination, unit, correction_mode;
    uint32_t dirty, flags, now;
    int16_t raw[4], offset[4], stored[4], correction, hub;
    uint32_t stamp;
} Sensors;

int cached_reading(Sensors *s);
int secondary(Sensors *s);
