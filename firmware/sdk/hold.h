#pragma once
#include <stdint.h>

void neo_hold_open(void);
void neo_hold_event(unsigned code);
uint8_t neo_hold_active(void);
