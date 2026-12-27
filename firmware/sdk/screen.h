#pragma once
#include "application.h"
#include "display.h"

void neo_screen(Display *d, Snapshot *state, int cached, unsigned year);
void neo_keys_init(void);
void neo_keys_tick(void);
void neo_repeat(unsigned ticks);
void neo_clock_fault(void);
