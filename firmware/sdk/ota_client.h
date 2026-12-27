#pragma once
#include <stdint.h>

void neo_ota_receive(uint8_t endpoint, const uint8_t *frame, unsigned length);
void neo_ota_service(void);
void neo_ota_tick(void);
void neo_ota_cancel(void);
