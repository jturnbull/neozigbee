#include "persistence.h"
#include <stddef.h>

_Static_assert(offsetof(NeoConfig, system) == 476, "v35 settings length");
_Static_assert(sizeof(NeoConfig) == 612, "v35 payload sizes");

// 0x08012e14, CRC-16/CCITT with initial value 0xffff.
static uint16_t crc16(const uint8_t *p, unsigned size) {
  uint16_t crc = 0xffff;
  for (unsigned i = 0; i < size; i++) {
    crc = (crc >> 8) ^ (crc << 8) ^ p[i];
    crc ^= (crc & 255) >> 4;
    crc ^= crc << 12;
    crc ^= (crc & 255) << 5;
  }
  return crc;
}

// 0x0801b2c4 checks the CRC over the entire file before loading the payload.
// File lengths are fixed here by the NeoFiles layout.
static int load_record(uint8_t *dst, const uint8_t *file, unsigned size) {
  if (crc16(file, size + 2))
    return 0;
  for (unsigned i = 0; i < size; i++)
    dst[i] = file[i];
  return 1;
}

// 0x08018486 checks the first copy and uses the second only on failure.
unsigned neo_load(const NeoFiles *files, NeoConfig *config) {
  unsigned mask = 0;
  for (unsigned i = 0; i < 2; i++) {
    if (load_record(config->system, files->system[i], sizeof config->system)) {
      if (!config->system[4]) // 0x0801c840
        config->system[4] = 10;
      mask |= NEO_SYSTEM;
      break;
    }
  }
  for (unsigned i = 0; i < 2; i++) {
    if (load_record((uint8_t *)config, files->settings[i],
                    offsetof(NeoConfig, system))) {
      mask |= NEO_SETTINGS;
      break;
    }
  }
  return mask;
}

// 0x0801b448 appends the checksum most significant byte first.
static void save_record(uint8_t *file, const uint8_t *src, unsigned size) {
  for (unsigned i = 0; i < size; i++)
    file[i] = src[i];
  uint16_t crc = crc16(src, size);
  file[size] = crc >> 8;
  file[size + 1] = crc;
}

void neo_save(NeoFiles *files, const NeoConfig *config, unsigned mask) {
  if (mask & NEO_SETTINGS)
    for (unsigned i = 0; i < 2; i++)
      save_record(files->settings[i], (const uint8_t *)config,
                  offsetof(NeoConfig, system));
  if (mask & NEO_SYSTEM)
    for (unsigned i = 0; i < 2; i++)
      save_record(files->system[i], config->system, sizeof config->system);
}
