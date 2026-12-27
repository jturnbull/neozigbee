#pragma once
#include "schedule_extra.h"

enum { NEO_SETTINGS = 1, NEO_SYSTEM = 2 };

// Fixed-size file contents. The final two bytes of each file hold a CRC.
typedef struct {
  uint8_t settings[2][478]; // files 5 and 6
  uint8_t system[2][138];   // files 7 and 8
} NeoFiles;

typedef struct {
  Settings settings;
  uint8_t tail[56]; // preserve the remaining settings bytes across edits
  uint8_t system[136];
} NeoConfig;

// Returns a mask of records successfully restored. Missing or corrupt pairs
// leave the corresponding config bytes untouched for factory initialisation.
unsigned neo_load(const NeoFiles *files, NeoConfig *config);
void neo_save(NeoFiles *files, const NeoConfig *config, unsigned mask);
