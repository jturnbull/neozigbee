// v35 0x080198d0, 0x08017784 and 0x0801980c. Scan one channel at
// a time, then try its unique candidates in reverse discovery order.
#include PLATFORM_HEADER
#include "stack/include/ember.h"
#include "hal/hal.h"
#include "commissioning.h"
#include "application.h"
#include "join.h"

enum Phase { IDLE, SCANNING, JOINING, CONTINUE, LEAVING };
static enum Phase phase;
static uint8_t channel, count;
// The coordinator can request a timed search using ordinary panel pairing.
enum Migration { MIGRATION_NONE, MIGRATION_QUEUED, MIGRATION_SEARCH };
static enum Migration automatic;
static uint32_t next_attempt, expires;
static NeoCandidate candidates[4];

uint8_t neo_join_active(void) { return phase != IDLE; }

// 0x0801cbe2. These flags drive the steady and blinking network icons.
// Keep all unrelated thermostat bits and flag a report only on change.
static void network_flags(unsigned flags) {
  uint32_t next = (snapshot.runtime.flags & ~0x700u) | flags;
  if (next != snapshot.runtime.flags) {
    snapshot.runtime.flags = next;
    dirty |= 0x40;
  }
}

static void synchronise(void) {
  switch (emberNetworkState()) {
  case EMBER_NO_NETWORK:
    network_flags(0);
    break;
  case EMBER_JOINING_NETWORK:
    network_flags(0x200);
    break;
  case EMBER_JOINED_NETWORK:
  case EMBER_JOINED_NETWORK_NO_PARENT:
    network_flags(0x100);
    snapshot.channel = emberGetRadioChannel();
    break;
  case EMBER_LEAVING_NETWORK:
    network_flags(0x400);
    break;
  }
}

// 0x08012ede restores saved network parameters only for a router.
void neo_network_restore(void) {
  EmberNodeType node;
  if (emberGetNodeType(&node) == EMBER_SUCCESS && node == EMBER_ROUTER)
    emberNetworkInit();
  synchronise();
}

static void finish(void) {
  phase = IDLE;
  count = 0;
  next_attempt = snapshot.uptime + 4;
  synchronise();
  dirty |= 4;
}

static EmberStatus scan_next(void) {
  uint32_t mask = neo_scan_mask();
  while (++channel <= 26) {
    uint32_t bit = 1u << channel;
    if (!(mask & bit))
      continue;
    phase = SCANNING;
    EmberStatus status = emberStartScan(EMBER_ACTIVE_SCAN, bit, 3);
    if (status != EMBER_SUCCESS)
      finish();
    return status;
  }
  finish();
  return EMBER_SUCCESS;
}

uint8_t neo_join_start(void) {
  if (neo_radio_failed || phase != IDLE || emberNetworkState() != EMBER_NO_NETWORK)
    return EMBER_INVALID_CALL;
  network_flags(0x200);
  channel = 10;
  return scan_next();
}

void emberNetworkFoundHandler(EmberZigbeeNetwork *network) {
  if (phase != SCANNING || network->channel != channel)
    return;
  NeoCandidate beacon = {.pan = network->panId,
                         .channel = network->channel,
                         .permit = network->allowingJoin,
                         .profile = network->stackProfile,
                         .update_id = network->nwkUpdateId};
  halCommonMemCopy(beacon.network, network->extendedPanId, 8);
  emberGetLastHopLqi(&beacon.lqi);
  emberGetLastHopRssi(&beacon.rssi);
  count += neo_candidate_add(candidates, count, COUNTOF(candidates), &beacon);
}

// Active discovery never consumes an energy result.
void emberEnergyScanResultHandler(int8u channel, int8s rssi) {
  (void)channel;
  (void)rssi;
}

static void advance(void) {
  while (count) {
    NeoCandidate *network = &candidates[--count];
    if (network->pan == 0xffff)
      continue;
    EmberNetworkParameters parameters = {.panId = network->pan,
                                         .radioChannel = network->channel,
                                         .radioTxPower = 5,
                                         .joinMethod =
                                             EMBER_USE_MAC_ASSOCIATION};
    halCommonMemCopy(parameters.extendedPanId, network->network, 8);
    EmberInitialSecurityState security = {
        .bitmask = EMBER_HAVE_PRECONFIGURED_KEY | EMBER_REQUIRE_ENCRYPTED_KEY};
    // Public Zigbee interoperability link key, never a site's network key.
    static const uint8_t initial[16] = "ZigBeeAlliance09";
    halCommonMemCopy(emberKeyContents(&security.preconfiguredKey), initial, 16);
    if (emberSetInitialSecurityState(&security) != EMBER_SUCCESS) {
      finish();
      return;
    }
    phase = JOINING;
    if (emberJoinNetwork(EMBER_ROUTER, &parameters) != EMBER_SUCCESS)
      phase = CONTINUE;
    return;
  }
  scan_next();
}

void emberScanCompleteHandler(int8u completed, EmberStatus status) {
  (void)completed;
  if (phase != SCANNING)
    return;
  if (status != EMBER_SUCCESS)
    finish();
  else
    advance();
}

// 0x08016662. The stack confirms membership asynchronously.
void neo_join_status(uint8_t status) {
  if (status == EMBER_NETWORK_UP ||
      status == EMBER_TRUST_CENTER_EUI_HAS_CHANGED) {
    automatic = MIGRATION_NONE;
    finish();
  } else if (phase == JOINING &&
             (status == EMBER_JOIN_FAILED ||
              status == EMBER_CANNOT_JOIN_AS_ROUTER ||
              (status >= EMBER_NO_BEACONS &&
               status <= EMBER_PRECONFIGURED_KEY_REQUIRED))) {
    phase = CONTINUE;
  } else if (status == EMBER_NETWORK_DOWN || status == EMBER_MOVE_FAILED) {
    finish();
  } else {
    synchronise();
    dirty |= 4;
  }
}

// FD05 manufacturer command 0x40: revision, target EUI64.
uint8_t neo_handover(uint16_t sender, const uint8_t *p, unsigned n) {
  if (sender || n != 14 || p[0] != 0x15 || p[1] != 0xc4 || p[2] != 0x10 ||
      p[4] != 0x40 || p[5] != NEO_REVISION || phase != IDLE || automatic ||
      neo_leave_requested || emberNetworkState() != EMBER_JOINED_NETWORK)
    return 0;
  const uint8_t *local = emberGetEui64();
  for (unsigned i = 0; i < 8; ++i)
    if (p[6+i] != local[i])
      return 0;
  automatic = MIGRATION_QUEUED;
  next_attempt = snapshot.uptime + 2;
  expires = snapshot.uptime + 120;
  return 1;
}

void neo_join_service(void) {
  if (automatic && (int32_t)(snapshot.uptime - expires) >= 0) {
    if (phase == SCANNING)
      emberStopScan();
    finish();
    automatic = MIGRATION_NONE;
  }
  if (automatic && phase == IDLE && (int32_t)(snapshot.uptime - next_attempt) >= 0) {
    if (automatic == MIGRATION_QUEUED) {
      automatic = MIGRATION_SEARCH;
      neo_leave_requested = 1;
    } else if (emberNetworkState() == EMBER_NO_NETWORK) {
      next_attempt = snapshot.uptime + 4;
      neo_join_start();
      return;
    }
  }
  // FD05 0x101 offset 2 queues the leave after its reply has been submitted.
  // Clear cached scan candidates so a stale completion cannot rejoin.
  if (neo_leave_requested) {
    neo_leave_requested = 0;
    if (phase == SCANNING)
      emberStopScan();
    count = 0;
    phase = LEAVING;
    if (emberLeaveNetwork() == EMBER_SUCCESS)
      synchronise();
    else {
      automatic = MIGRATION_NONE;
      finish();
    }
  } else if (phase == CONTINUE)
    advance();
}
