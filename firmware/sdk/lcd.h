#pragma once
#include "display.h"

extern Display neo_display;

void neo_lcd_init(void);
void neo_lcd_service(void);
int neo_spi_idle(void);
