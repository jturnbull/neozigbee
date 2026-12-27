#pragma once
#include <stdint.h>

void neo_network_restore(void);

// Called by SET 01. Starting a scan is distinct from joining a network.
uint8_t neo_join_start(void);
void neo_join_status(uint8_t status);
uint8_t neo_handover(uint16_t, const uint8_t *, unsigned);
void neo_join_service(void);
uint8_t neo_join_active(void);
extern uint8_t neo_radio_failed;
