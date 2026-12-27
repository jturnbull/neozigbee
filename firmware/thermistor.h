#pragma once
#include <stdint.h>

// Pass averaged ADC values in channel order, zero for disconnected probes.
// raw holds the previous readings in v35 units, initially INT16_MAX.
void neo_temperatures(int16_t raw[4], const uint32_t adc[4], unsigned fahrenheit,
                      unsigned probe_type);
