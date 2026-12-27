#include PLATFORM_HEADER
#include "stack/include/ember.h"

#include "hal/hal.h"
#include "application.h"
#include "ota_client.h"
#include "join.h"

int schedule_report(unsigned, uint8_t *, const uint8_t *, unsigned);
int status_report(unsigned, uint8_t *, const Settings *, Runtime *, uint32_t,
                  uint32_t, uint8_t);

_Static_assert(sizeof(Settings) == 0x1a4, "settings span");
_Static_assert(sizeof(Runtime) == 0x4c, "runtime span");

int neo_report(unsigned block, uint8_t *out, Snapshot *snapshot) {
  Settings *s = &snapshot->settings;
  if (block >= 0x102 && block <= 0x109)
    return schedule_report(block, out, (const uint8_t *)s + 0x82, s->flags);
  return status_report(block, out, s, &snapshot->runtime, snapshot->wall,
                       snapshot->uptime, snapshot->channel);
}

// Endpoint and clusters from the v35 endpoint table.
int8u emberEndpointCount = 1;
static const EmberEndpointDescription description = {0xc001, 5, 0, 2, 2};
static const int16u input[] = {0, 0xfd05}, output[] = {0x19, 0x704};
EmberEndpoint emberEndpoints[] = {{1, &description, input, output}};
Snapshot snapshot;
uint8_t response[68];
volatile uint8_t response_length;
unsigned neo_request(const uint8_t *request, unsigned size, uint8_t *reply,
                     Snapshot *state) {
  if (size < 7)
    return 0;
  if ((request[0] != 5 && request[0] != 21) || request[1] != 0xc4 ||
      request[2] != 0x10)
    return 0;
  unsigned block = request[5] | (request[6] << 8);
  unsigned error = 0;
  switch (request[4]) {
  case 0:
    if (size != 7)
      return 0;
    break;
  case 1:
    if (size < 9 || request[8] != size - 9)
      return 0;
    if (block == 0x101 || block == 0x10a)
      error = status_write(state, block, request[7], request[8], request + 9);
    else
      error = schedule_write(&state->settings, block, request[7], request[8],
                             request + 9);
    break;
  case 2:
    if (size != 10)
      return 0;
    error = status_bit(state, block, request[7], request[8], request[9]);
    break;
  default:
    return 0;
  }
  halCommonMemCopy(reply, request, 7);
  reply[0] |= 8;
  if (request[4])
    reply[4] = 1;
  reply[7] = error ? error : neo_report(block, reply + 8, state);
  if (reply[7])
    reply[8] = 0;
  return 9 + reply[8];
}
// v35 0x080131f4 allocates a linked message, sends it, then releases
// the caller's reference. Keep the last frame visible to the emulator.
static EmberStatus unicast(EmberNodeId destination, uint8_t endpoint, uint16_t cluster) {
  EmberApsFrame frame = {.profileId = 0xc001,
                         .clusterId = cluster,
                         .sourceEndpoint = 1,
                         .destinationEndpoint = endpoint,
                         .options = 0x1140};
  EmberMessageBuffer buffer = emberFillLinkedBuffers(response, response_length);
  if (buffer == EMBER_NULL_MESSAGE_BUFFER)
    return EMBER_NO_BUFFERS;
  EmberStatus status =
      emberSendUnicast(EMBER_OUTGOING_DIRECT, destination, &frame, buffer);
  emberReleaseMessageBuffer(buffer);
  return status;
}

// The original endpoint exposes ZCL version and power source. Return an
// explicit unsupported attribute result for optional interview attributes.
unsigned neo_basic(const uint8_t *request, unsigned size, uint8_t *out) {
  if (size < 5 || !(size & 1) || (request[0] & ~0x10) || request[2] != 0)
    return 0;
  out[0] = 0x18;
  out[1] = request[1];
  out[2] = 1;
  unsigned used = 3;
  for (unsigned i = 3; i < size; i += 2) {
    unsigned id = request[i] | (request[i+1] << 8);
    if (used + 5 > sizeof response)
      return 0;
    out[used++] = request[i];
    out[used++] = request[i+1];
    if (id != 0 && id != 7) {
      out[used++] = 0x86;
      continue;
    }
    out[used++] = 0;
    out[used++] = id ? 0x30 : 0x20;
    out[used++] = id ? 0 : 1;
  }
  return used;
}

void report_read(uint16_t block);
void emberIncomingMessageHandler(EmberIncomingMessageType type,
                                 EmberApsFrame *aps,
                                 EmberMessageBuffer message) {
  uint8_t request[73];
  unsigned length = emberMessageBufferLength(message);
  response_length = 0;
  if (aps->profileId == 0xc001 && aps->clusterId == 0 &&
      aps->destinationEndpoint == 1 && type == EMBER_INCOMING_UNICAST &&
      length <= sizeof request) {
    emberCopyFromLinkedBuffers(message, 0, request, length);
    response_length = neo_basic(request, length, response);
    if (response_length)
      unicast(emberGetSender(), aps->sourceEndpoint, 0);
    return;
  }
  if (aps->profileId == 0xc001 && aps->clusterId == 25 &&
      aps->destinationEndpoint == 1 && type == EMBER_INCOMING_UNICAST &&
      emberGetSender() == 0 && length <= sizeof request) {
    emberCopyFromLinkedBuffers(message, 0, request, length);
    neo_ota_receive(aps->sourceEndpoint, request, length);
    return;
  }
  if (aps->profileId != 0xc001 || aps->clusterId != 0xfd05 ||
      aps->destinationEndpoint != 1 || length < 7 || length > sizeof request ||
      type != EMBER_INCOMING_UNICAST)
    return;
  emberCopyFromLinkedBuffers(message, 0, request, length);
  if (request[4] == 0x40) {
    if (aps->sourceEndpoint == 1 && neo_handover(emberGetSender(), request, length)) {
      halCommonMemCopy(response, request, length);
      response[0] |= 8;
      response_length = length;
      unicast(0, 1, 0xfd05);
    }
    return;
  }
  response_length = neo_request(request, length, response, &snapshot);
  if (response_length) {
    EmberNodeId sender = emberGetSender();
    if (unicast(sender, aps->sourceEndpoint, 0xfd05) == EMBER_SUCCESS && sender == 0)
      report_read(request[5] | (request[6] << 8));
  }
}

// v35 0x08018844. Only a delivered manufacturer message to the
// coordinator establishes recent contact. Association alone is insufficient.
static uint16_t contact_ticks;
void neo_contact_tick(void) {
  if (contact_ticks && (--contact_ticks == 0 || !(snapshot.runtime.flags & 0x100))) {
    contact_ticks = 0;
    snapshot.runtime.flags &= ~0x1000u;
    dirty |= 0x40;
  }
}

volatile EmberStatus last_sent;
void emberMessageSentHandler(EmberOutgoingMessageType type, int16u destination,
                             EmberApsFrame *aps, EmberMessageBuffer m,
                             EmberStatus status) {
  last_sent = status;
  if (status == EMBER_SUCCESS && type == EMBER_OUTGOING_DIRECT &&
      destination == 0 && aps->profileId == 0xc001 && aps->clusterId == 0xfd05 &&
      (snapshot.runtime.flags & 0x100)) {
    if (!(snapshot.runtime.flags & 0x1000)) dirty |= 0x40;
    snapshot.runtime.flags |= 0x1000;
    contact_ticks = 4800;
  }
}
void emberStackStatusHandler(EmberStatus status) {
  if (status == EMBER_NETWORK_DOWN) neo_ota_cancel();
  neo_join_status(status);
}

uint8_t sequence;
unsigned capture_report(uint16_t block) {
  uint8_t header[] = {0x0d, 0xc4,        0x10,       ++sequence,
                      3,    block & 255, block >> 8, 0};
  response_length = 0;
  if (neo_report(block, response + 8, &snapshot))
    return 0;
  halCommonMemCopy(response, header, sizeof header);
  response_length = 9 + response[8];
  return unicast(0, 1, 0xfd05) == EMBER_SUCCESS;
}
