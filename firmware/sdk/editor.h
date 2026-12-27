#pragma once
#include <stdint.h>

uint8_t neo_editor_active(void);
void neo_editor_open(unsigned menu_bit);
void neo_editor_event(unsigned code);
void neo_editor_tick(void);
void neo_mode_open(void);
