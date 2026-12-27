#pragma once
#include "control.h"
typedef struct {
    uint32_t deadline, preheat_start;
    int16_t cached, live, secondary, heat, cool, limit;
    uint16_t differential;
    uint8_t selector, faults, operation, equipment, hours, delay;
} Regulation;

void regulate(Control *c, Regulation *r);
int probe_fault(const Regulation *);
