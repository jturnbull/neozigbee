#pragma once
#include <stdint.h>

typedef struct {
  uint16_t pan;
  uint8_t channel, permit, network[8], profile, update_id, lqi;
  int8_t rssi;
} NeoCandidate;

uint32_t neo_scan_mask(void);
// Called for beacons collected during the cold-start joinable network scan.
// Returns one on insertion. The caller owns the count and storage.
int neo_candidate_add(NeoCandidate *list, unsigned count, unsigned capacity,
                      const NeoCandidate *beacon);
