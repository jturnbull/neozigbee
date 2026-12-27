#include "filesystem.h"

enum { SECTORS = 14, STRIDE = 4096, DATA = 18, END = 0xff8, NONE = 0xffff };
typedef struct {
  uint16_t id, previous, length, next;
} Sector;

static unsigned word(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }

// Read-only counterpart of 0x0801a114. Omit bad, unformatted, unallocated,
// uncommitted and deleted sectors without erasing or repairing the medium.
static int inspect(Sector *s, unsigned base, NeoRead read) {
  uint8_t head[DATA], tail[8];
  s->id = NONE;
  if (!read(base, head, sizeof head) || !read(base + END, tail, sizeof tail))
    return 0;
  if (word(head) != NONE || word(head + 2) != NONE || word(head + 4) ||
      word(head + 10) || word(head + 12) || word(tail + 4) ||
      word(tail + 6) != NONE)
    return 1;
  s->id = word(head + 14);
  s->previous = word(head + 16);
  s->length = word(tail);
  s->next = word(tail + 2);
  return 1;
}

// 0x0801aa40 validates the links before a file is published by the mount.
static int chain_size(const Sector *sectors, unsigned index, unsigned id) {
  unsigned previous = NONE, size = 0;
  for (unsigned n = 0; n < SECTORS && index < SECTORS; n++) {
    const Sector *s = &sectors[index];
    if (s->id != id || s->previous != previous || s->length > END - DATA)
      return -1;
    size += s->length;
    previous = index;
    index = s->next;
    if (index == NONE)
      return (int)size;
  }
  return -1;
}

// 0x0801a83e locates the first head. 0x0801ad6e continues across sectors.
static int fetch(const Sector *sectors, unsigned id, uint8_t *out, int length,
                 NeoRead read) {
  for (unsigned i = 0; i < SECTORS; i++) {
    if (sectors[i].id != id || sectors[i].previous != NONE)
      continue;
    int size = chain_size(sectors, i, id);
    if (size < 0)
      continue;
    if (size != length)
      return 0;
    while (i != NONE) {
      uint16_t n = sectors[i].length;
      if (n && !read(i * STRIDE + DATA, out, n))
        return 0;
      out += n;
      i = sectors[i].next;
    }
    return 1;
  }
  return 0;
}

unsigned neo_read_files(NeoFiles *files, NeoRead read) {
  Sector sectors[SECTORS];
  for (unsigned i = 0; i < SECTORS; i++)
    inspect(&sectors[i], i * STRIDE, read);
  unsigned mask = 0;
  for (unsigned i = 0; i < 4; i++) {
    uint8_t *out = i < 2 ? files->settings[i] : files->system[i - 2];
    unsigned length =
        i < 2 ? sizeof files->settings[0] : sizeof files->system[0];
    if (fetch(sectors, 5 + i, out, length, read))
      mask |= 1u << i;
    else
      for (unsigned j = 0; j < length; j++)
        out[j] = 0xff;
  }
  return mask;
}

typedef struct {
  NeoRead read;
  NeoProgram program;
  NeoErase erase;
} Store;

static int verified(Store *io, unsigned addr, const uint8_t *data,
                    unsigned size) {
  uint8_t buf[32];
  if (!io->program(addr, data, size))
    return 0;
  while (size) {
    unsigned count = size > sizeof buf ? sizeof buf : size;
    if (!io->read(addr, buf, count))
      return 0;
    for (unsigned i = 0; i < count; i++)
      if (buf[i] != data[i])
        return 0;
    addr += count;
    data += count;
    size -= count;
  }
  return 1;
}
static int field(Store *io, unsigned addr, unsigned value, unsigned size) {
  uint8_t bytes[] = {value, value >> 8, value >> 16, value >> 24};
  return verified(io, addr, bytes, size);
}

// 0x0801a718. A sector is ready for allocation after its wear counter
// has been verified and the second format marker is programmed.
static int format(Store *io, unsigned base, uint32_t wear) {
  uint8_t check[4];
  return io->erase(base) && io->read(base + 4, check, 4) &&
         word(check) == NONE && word(check + 2) == NONE &&
         field(io, base + 4, 0, 2) && field(io, base + 6, wear, 4) &&
         field(io, base + 10, 0, 2);
}

// Only format erased storage. Preserve unrecognised or partly programmed
// media for recovery instead of performing the v35 whole-chip erase.
static int erased(NeoRead read, unsigned base) {
  uint8_t buf[128];
  for (unsigned i = 0; i < STRIDE; i += sizeof buf) {
    if (!read(base + i, buf, sizeof buf))
      return -1;
    for (unsigned j = 0; j < sizeof buf; j++)
      if (buf[j] != 255)
        return 0;
  }
  return 1;
}

// A missing file on formatted storage may be created. A file with a bad
// CRC is different and must survive investigation if both copies failed.
unsigned neo_absent_records;

// Mount phases in 0x0801a114. Inspect all sectors before writing anything.
int neo_recover(NeoRead read, NeoProgram program, NeoErase erase) {
  Store io = {read, program, erase};
  Sector map[SECTORS];
  neo_absent_records = 0;
  unsigned blank = 0, interrupted = 0, allocated = 0, used = 0;
  uint32_t minimum = UINT32_MAX;
  for (unsigned i = 0; i < SECTORS; i++) {
    unsigned base = i * STRIDE;
    uint8_t h[DATA], t[8];
    map[i].id = NONE;
    if (!read(base, h, sizeof h) || !read(base + END, t, sizeof t))
      return 0;
    if (word(h) != NONE || word(h + 2) != NONE)
      continue;
    if (word(h + 4) || word(h + 10)) {
      int empty = erased(read, base);
      if (empty < 0)
        return 0;
      if (empty)
        blank |= 1u << i;
      continue;
    }
    if (word(t + 6) != NONE || word(h + 12) == NONE) {
      uint32_t wear = word(h + 6) | (word(h + 8) << 16);
      if (word(t + 6) != NONE)
        wear++;
      if (wear < minimum)
        minimum = wear;
      continue;
    }
    if (word(h + 12) || word(t + 4)) {
      interrupted |= 1u << i;
      continue;
    }
    allocated |= 1u << i;
    map[i] = (Sector){word(h + 14), word(h + 16), word(t), word(t + 2)};
  }
  // Publish the first valid chain of each file ID. Invalid links, cycles,
  // duplicate heads and detached tails never enter the used mask.
  uint32_t ids[2] = {0, 0};
  for (unsigned i = 0; i < SECTORS; i++) {
    unsigned id = map[i].id;
    if (id >= 64 || map[i].previous != NONE || ids[id / 32] & (1u << (id % 32)))
      continue;
    if (chain_size(map, i, id) < 0)
      continue;
    ids[id / 32] |= 1u << (id % 32);
    for (unsigned j = i; j != NONE; j = map[j].next)
      used |= 1u << j;
  }
  if (minimum == UINT32_MAX)
    minimum = 0;
  if (blank && minimum > UINT32_MAX - 3)
    return 0;
  for (unsigned i = 0; i < SECTORS; i++)
    if ((blank >> i & 1) && !format(&io, i * STRIDE, minimum + 2))
      return 0;
  unsigned retire = interrupted | (allocated & ~used);
  for (unsigned i = 0; i < SECTORS; i++)
    if ((retire >> i & 1) && !field(&io, i * STRIDE + 4094, 0, 2))
      return 0;
  if (!(ids[0] & ((1u << 5) | (1u << 6))))
    neo_absent_records |= NEO_SETTINGS;
  if (!(ids[0] & ((1u << 7) | (1u << 8))))
    neo_absent_records |= NEO_SYSTEM;
  return 1;
}

// Keep the old chain until the new head and its CRC have been verified.
// A complete configuration file fits in one sector. Only use sectors
// already formatted for this file system, preserving unrelated data.
static int replace(Store *io, unsigned id, const uint8_t *src, unsigned size) {
  Sector sectors[SECTORS];
  unsigned remove = 0;
  for (unsigned i = 0; i < SECTORS; i++)
    if (!inspect(&sectors[i], i * STRIDE, io->read)) return 0;
  for (unsigned i = 0; i < SECTORS; i++) {
    if (sectors[i].id != id || sectors[i].previous != NONE)
      continue;
    if (chain_size(sectors, i, id) < 0)
      return 0;
    for (unsigned j = i; j != NONE; j = sectors[j].next)
      remove |= 1u << j;
    break;
  }
  // 0x0801a8a0 prefers the lowest erase count after reclamation.
  unsigned best = NONE, min = UINT32_MAX, erase = 0;
  for (unsigned i = 0; i < SECTORS; i++) {
    uint8_t h[18], tail[8];
    if (!io->read(i * STRIDE, h, 18) || !io->read(i * STRIDE + END, tail, 8))
      return 0;
    if (word(h) != NONE || word(h + 2) != NONE || word(h + 4) || word(h + 10))
      continue;
    int deleted = word(tail + 6) == 0;
    if (!deleted && (word(h + 12) != NONE || word(tail + 6) != NONE))
      continue;
    uint32_t count = word(h + 6) | (word(h + 8) << 16);
    if (count == UINT32_MAX)
      continue;
    count += deleted;
    if (count < min) {
      min = count;
      best = i;
      erase = deleted;
    }
  }
  if (best == NONE)
    return 0;
  unsigned base = best * STRIDE;
  if (erase && !format(io, base, min))
    return 0;
  // 0x0801ae36 writes payload and CRC separately. 0x0801a794 commits last.
  if (!(field(io, base + 12, 0, 2) && field(io, base + 14, id, 2) &&
         field(io, base + 16, NONE, 2) &&
         verified(io, base + DATA, src, size - 2) &&
         verified(io, base + DATA + size - 2, src + size - 2, 2) &&
         field(io, base + END, size, 2) && field(io, base + END + 2, NONE, 2) &&
         field(io, base + END + 4, 0, 2)))
    return 0;
  for (unsigned i = 0; i < SECTORS; i++)
    if ((remove >> i & 1) && !field(io, i * STRIDE + 4094, 0, 2))
      return 0;

  return 1;
}

unsigned neo_write_files(const NeoFiles *files, unsigned mask, NeoRead read,
                         NeoProgram program, NeoErase erase) {
  Store io = {read, program, erase};
  unsigned result = 0;
  if ((mask & NEO_SETTINGS) && replace(&io, 5, files->settings[0], 478) &&
      replace(&io, 6, files->settings[1], 478))
    result |= NEO_SETTINGS;
  if ((mask & NEO_SYSTEM) && replace(&io, 7, files->system[0], 138) &&
      replace(&io, 8, files->system[1], 138))
    result |= NEO_SYSTEM;
  return result;
}
