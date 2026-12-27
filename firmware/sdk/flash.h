#pragma once
#include <stdint.h>

// Physical addresses on the external flash. SC2 is shared with the RTC and
// display, so complete a transaction before handing the bus to another driver.
int neo_flash_init(void);
int neo_flash_read(uint32_t address, uint8_t *dst, uint16_t length);
int neo_flash_program(uint32_t address, const uint8_t *src, uint16_t length);
int neo_flash_erase(uint32_t address);

// Logical OTA offset measured from the end of the file area.
int neo_ota_erase(uint32_t offset);
