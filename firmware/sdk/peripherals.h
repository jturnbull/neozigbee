#pragma once
#include <stdint.h>

extern uint32_t neo_adc[4]; // v35 0x08022e0e results in ADC channel order
extern uint32_t neo_wall;
extern volatile uint32_t neo_adc_batches;
extern uint8_t neo_clock_valid, neo_clock_reset;
void neo_refresh_clock(void);
void neo_peripherals_init(void);
void neo_peripherals_service(void);
unsigned relay_mask(unsigned flags, unsigned equipment);
void neo_relays(unsigned mask);
int neo_twi_read(uint8_t address, uint8_t reg, uint8_t *dst, unsigned count);
int neo_set_clock(uint32_t wall);
