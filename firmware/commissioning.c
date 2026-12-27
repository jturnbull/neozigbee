#include "commissioning.h"

_Static_assert(sizeof(NeoCandidate) == 16, "v35 scan record");

// The destination coordinator can use any 2.4 GHz Zigbee channel.
uint32_t neo_scan_mask(void) { return 0x07fff800; }

static int same_id(const uint8_t *a, const uint8_t *b, unsigned size) {
  for (unsigned i = 0; i < size; i++)
    if (a[i] != b[i])
      return 0;
  return 1;
}

int neo_candidate_add(NeoCandidate *list, unsigned count, unsigned capacity,
                      const NeoCandidate *beacon) {
  if (beacon->channel >= 32 || !(neo_scan_mask() & (1u << beacon->channel)) ||
      !beacon->permit || beacon->profile != 2 ||
      beacon->pan == 0xffff || count >= capacity)
    return 0;
  for (unsigned i = 0; i < count; i++)
    if (same_id(list[i].network, beacon->network, 8))
      return 0;
  list[count] = *beacon;
  return 1;
}
