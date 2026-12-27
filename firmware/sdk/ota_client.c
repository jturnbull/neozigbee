// Coordinator-initiated Zigbee OTA on the neoStat profile. The bootloader
// exposes a logical storage window after the thermostat's filesystem.
#include PLATFORM_HEADER
#include "stack/include/ember.h"
#include "hal/hal.h"
#include "hal/micro/bootloader-interface-app.h"
#include "ota_client.h"
#include "flash.h"

enum { IDLE, QUERY, BLOCK, VERIFY, END, WAIT };
enum { HEADER = 62, HEADER_AT = 0x31faa, BLOCK_LIMIT = 40, SECTOR = 4096 };
// 144-byte EBL prefix, 81 page records, first 128 bytes held in the prefix.
enum {
  RECORD_TAG = 144 + 81 * (8 + 2048) - 128,
  WIRE_SIZE = HEADER + RECORD_TAG + 104
};
static uint8_t phase, server, sequence_id, retries, opened;
static uint32_t version, total, offset, timeout;
static uint8_t header[HEADER];

static uint32_t get32(const uint8_t *p) {
  return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v) {
  for (unsigned i = 0; i < 4; ++i)
    p[i] = v >> (8 * i);
}

void neo_ota_cancel(void) {
  phase = IDLE;
  if (opened)
    halAppBootloaderShutdown();
  opened = 0;
}

static void request(void) {
  uint8_t b[17] = {0x11, ++sequence_id, 1, 0, 2, 0x10, 17, 0};
  put32(b + 8, version);
  if (phase == BLOCK) {
    b[2] = 3;
    put32(b + 12, offset);
    b[16] = BLOCK_LIMIT;
  } else if (phase == END)
    b[2] = 6;
  timeout = 10;
  EmberApsFrame aps = {.profileId = 0xc001,
                       .clusterId = 25,
                       .sourceEndpoint = 1,
                       .destinationEndpoint = server,
                       .options = EMBER_APS_OPTION_RETRY};
  EmberMessageBuffer msg = emberFillLinkedBuffers(b, phase == BLOCK ? 17 : 12);
  if (msg != EMBER_NULL_MESSAGE_BUFFER) {
    emberSendUnicast(EMBER_OUTGOING_DIRECT, 0, &aps, msg);
    emberReleaseMessageBuffer(msg);
  }
}

static int identity(const uint8_t *p) {
  return get32(p) == 0x00111002 && get32(p + 4) == version;
}

static int write_checked(uint32_t addr, const uint8_t *data, unsigned n) {
  uint8_t readback[HEADER];
  if (n > HEADER || halAppBootloaderWriteRawStorage(addr, data, n) ||
      halAppBootloaderReadRawStorage(addr, readback, n))
    return 0;
  for (unsigned i = 0; i < n; ++i)
    if (data[i] != readback[i])
      return 0;
  return 1;
}

static int store(const uint8_t *p, unsigned size) {
  while (size && offset < HEADER) {
    header[offset++] = *p++;
    --size;
    if (offset == HEADER) {
      if (get32(header) != 0x0beef11e || get32(header + 4) != 0x00380100 ||
          header[8] || header[9] || !identity(header + 10) ||
          get32(header + 52) != total || header[56] || header[57] ||
          get32(header + 58) != total - HEADER || halAppBootloaderInit())
        return 0;
      opened = 1;
      if (!neo_ota_erase(0x31000))
        return 0;
    }
  }
  while (size) {
    uint32_t addr = offset - HEADER;
    unsigned space = SECTOR - addr % SECTOR;
    unsigned n = size < space ? size : space;
    if (space == SECTOR && !neo_ota_erase(addr))
      return 0;
    if (!write_checked(addr, p, n))
      return 0;
    offset += n;
    p += n;
    size -= n;
  }
  return 1;
}

void neo_ota_receive(uint8_t endpoint, const uint8_t *b, unsigned n) {
  if (!endpoint || endpoint > 240 || n < 3 || (b[0] & ~0x10) != 9)
    return;
  if (phase == IDLE && b[2] == 0 && n == 5 && b[3] == 0 && b[4] == 100) {
    server = endpoint;
    version = NEO_REVISION;
    phase = QUERY;
    retries = 0;
    request();
    return;
  }
  if (endpoint != server || b[1] != sequence_id)
    return;
  if (phase == QUERY && b[2] == 2) {
    if (n != 16 || b[3] || get32(b + 4) != 0x00111002 ||
        get32(b + 8) <= version || get32(b + 8) == 0xffffffff ||
        get32(b + 12) != WIRE_SIZE) {
      neo_ota_cancel();
      return;
    }
    version = get32(b + 8);
    total = get32(b + 12);
    offset = 0;
    phase = BLOCK;
  } else if (phase == BLOCK && b[2] == 5) {
    if (n < 18 || b[3] || !identity(b + 4) || get32(b + 12) != offset ||
        b[16] != n - 17 || b[16] > BLOCK_LIMIT || b[16] > total - offset ||
        !store(b + 17, b[16])) {
      neo_ota_cancel();
      return;
    }
    if (offset == total) {
      phase = VERIFY;
      timeout = 90;
      halAppBootloaderImageIsValidReset();
      return;
    }
  } else if (phase == END && b[2] == 7 && n == 19 && identity(b + 3)) {
    uint32_t now = get32(b + 11), when = get32(b + 15);
    if (when == 0xffffffff || when < now || when - now > 3600) {
      neo_ota_cancel();
      return;
    }
    timeout = when == now ? 1 : when - now;
    phase = WAIT;
    return;
  } else
    return;
  retries = 0;
  request();
}

// Refuse images carrying private provisioning data in the reserved tail.
static int blank_tail(void) {
  uint8_t page[8 + 36];
  if (halAppBootloaderReadRawStorage(RECORD_TAG, page, sizeof page) ||
      page[0] != 0xfd || page[1] != 3 || page[2] || page[3] != 40 ||
      page[4] != 8 || page[5] != 2 || page[6] != 0xa8 || page[7])
    return 0;
  for (unsigned i = 0; i < 36; ++i)
    if (page[8 + i] != 0xff)
      return 0;
  return 1;
}

// Run one bootloader step per main loop, between watchdog services.
void neo_ota_service(void) {
  if (phase != VERIFY)
    return;
  uint16_t result = halAppBootloaderImageIsValid();
  if (result == BL_IMAGE_IS_VALID_CONTINUE)
    return;
  if (!result || !blank_tail() || !write_checked(HEADER_AT, header, HEADER)) {
    neo_ota_cancel();
    return;
  }
  phase = END;
  retries = 0;
  request();
}

void neo_ota_tick(void) {
  if (phase == IDLE || --timeout)
    return;
  if (phase == WAIT) {
    neo_ota_cancel();
    halAppBootloaderInstallNewImage();
  } else if (phase == VERIFY || ++retries > 3)
    neo_ota_cancel();
  else
    request();
}
