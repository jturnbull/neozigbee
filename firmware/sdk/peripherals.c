#include PLATFORM_HEADER
#include "stack/include/ember.h"
#include "hal/hal.h"
#include "hal/micro/adc.h"
#include "peripherals.h"

int read_clock(const uint8_t raw[7], uint32_t *saved);

uint32_t neo_wall, neo_adc[4];
volatile uint32_t neo_adc_batches;
uint8_t neo_clock_valid;
uint8_t neo_clock_reset;
static uint16_t last_tick;

// SC2 clock bus, v35 0x08020b94 and 0x08020bce. Bound the wait for
// disconnected hardware and leave the controller disabled after each read.
static int command(unsigned op, unsigned done) {
  SC2_TWICTRL1 |= op;
  for (unsigned i = 0; i < 65536; ++i)
    if (SC2_TWISTAT & done)
      return 1;
  return 0;
}

static int send_byte(uint8_t byte) {
  SC2_DATA = byte;
  return command(SC_TWISEND, SC_TWITXFIN) && !(SC2_TWISTAT & SC_TWIRXNAK);
}

static int twi_read(uint8_t address, uint8_t reg, uint8_t *dst,
                    unsigned count) {
  if (!command(SC_TWISTART, SC_TWICMDFIN) || !send_byte(address) ||
      !send_byte(reg) || !command(SC_TWISTART, SC_TWICMDFIN) ||
      !send_byte(address | 1))
    return 0;
  while (count) {
    halResetWatchdog();
    if (--count)
      SC2_TWICTRL2 |= SC_TWIACK;
    else
      SC2_TWICTRL2 &= ~SC_TWIACK;
    if (!command(SC_TWIRECV, SC_TWIRXFIN))
      return 0;
    *dst++ = SC2_DATA;
  }
  return command(SC_TWISTOP, SC_TWICMDFIN);
}

static void twi_begin(void) {
  SC2_MODE = SC2_MODE_DISABLED;
  GPIO_PACFGL = (GPIO_PACFGL & ~0xff0u) | 0xdd0;
  SC2_RATELIN = 14;
  SC2_RATEEXP = 1;
  SC2_TWICTRL1 = 0;
  SC2_TWICTRL2 = 0;
  INT_SC2FLAG = 0;
  SC2_MODE = SC2_MODE_I2C;
}

int neo_twi_read(uint8_t address, uint8_t reg, uint8_t *dst, unsigned count) {
  twi_begin();
  int ok = twi_read(address, reg, dst, count);
  SC2_MODE = SC2_MODE_DISABLED;
  return ok;
}

static int clock_write(uint8_t reg, const uint8_t *src, unsigned n) {
  if (!command(SC_TWISTART, SC_TWICMDFIN) || !send_byte(0x64) ||
      !send_byte(reg))
    return 0;
  for (unsigned i = 0; i < n; i++)
    if (!send_byte(src[i]))
      return 0;
  return command(SC_TWISTOP, SC_TWICMDFIN);
}

uint32_t calendar_split(uint32_t, uint8_t *, uint8_t *, uint32_t);
static uint8_t bcd(uint8_t v) { return v + 6 * (v / 10); }

// 0x08018ca4 freezes the RTC while updating the seven time registers.
int neo_set_clock(uint32_t wall) {
  if (wall >= 3155760000u)
    return 0;
  uint8_t t[3], d[4], control;
  calendar_split(wall, t, d, 0);
  uint8_t raw[] = {bcd(t[0]), bcd(t[1]), bcd(t[2]),      0,
                   bcd(d[2]), bcd(d[1]), bcd(d[0] % 100)};
  twi_begin();
  int ok = twi_read(0x64, 0x1e, &control, 1);
  if (ok) {
    uint8_t freeze = control | 0x40, resume = control & ~0x40;
    ok = clock_write(0x1e, &freeze, 1) && clock_write(0x10, raw, 7);
    if (!clock_write(0x1e, &resume, 1))
      ok = 0;
  }
  neo_clock_valid =
      ok && twi_read(0x64, 0x10, raw, 7) && read_clock(raw, &neo_wall) &&
      neo_wall - wall <= 1;
  SC2_MODE = SC2_MODE_DISABLED;
  return neo_clock_valid;
}

// v35 0x080189a0. A failed transaction is not evidence of power loss.
// Repair only after reading the complete configuration. Keep each attempt
// bounded so a missing device cannot stall the panel or radio.
static int read_or_repair(void) {
  uint8_t status, cfg[3], raw[7];
  static const uint8_t reg[] = {0x1c, 0x1e, 0x1f};
  static const uint8_t expected[] = {0x84, 0x20, 0x33};
  if (!twi_read(0x64, 0x1d, &status, 1))
    return 0;
  for (unsigned i = 0; i < 3; i++) {
    if (!twi_read(0x64, reg[i], &cfg[i], 1))
      return 0;
  }
  // Control drift alone says nothing about the retained calendar. Resume
  // the oscillator and verify the controls before trusting a time sample.
  for (unsigned i = 0; i < 3; i++) {
    if (cfg[i] == expected[i])
      continue;
    if (!clock_write(reg[i], expected + i, 1) ||
        !twi_read(0x64, reg[i], &cfg[i], 1) || cfg[i] != expected[i])
      return 0;
  }
  if (!(status & 2)) {
    // Confirm malformed calendar data before replacing it. A failed read
    // leaves the calendar untouched and the next tick retries the bus.
    for (unsigned attempt = 0; attempt < 2; attempt++) {
      if (!twi_read(0x64, 0x10, raw, 7))
        return 0;
      if (read_clock(raw, &neo_wall))
        return 1;
    }
  }
  neo_clock_reset = 1;
  if (!neo_set_clock(NEO_BUILD_TIME))
    return 0;
  twi_begin();
  if (!twi_read(0x64, 0x1d, &status, 1))
    return 0;
  if (status & 2) {
    status &= ~2u;
    if (!clock_write(0x1d, &status, 1) ||
        !twi_read(0x64, 0x1d, &status, 1) || (status & 2))
      return 0;
  }
  return 1;
}

void neo_refresh_clock(void) {
  twi_begin();
  neo_clock_valid = read_or_repair();
  SC2_MODE = SC2_MODE_DISABLED;
}

static uint32_t sums[4];
static int16_t offset, span;
static uint16_t step;
static uint8_t invalid;

static void convert(unsigned positive) {
  // The local SDK build supplies bit 12 for the v35 range (0xf04d..0xf54d).
  halStartAdcConversion(ADC_USER_APP, ADC_REF_INT,
                        (positive << ADC_MUXN_BITS) | ADC_MUX_VREF2,
                        ADC_SAMPLE_CLOCKS_4096);
}

// Two reference conversions, v35 0x08022dcc.
static void calibrate(void) {
  uint16_t zero, ref;
  span = 0;
  convert(ADC_MUX_VREF2);
  if (halReadAdcBlocking(ADC_USER_APP, &zero) != EMBER_ADC_CONVERSION_DONE)
    return;
  convert(ADC_MUX_VREF);
  if (halReadAdcBlocking(ADC_USER_APP, &ref) == EMBER_ADC_CONVERSION_DONE) {
    span = ref - zero;
    offset = zero - span;
  }
}

// 0x08022d10, all four channels enabled by 0x08019f64.
static void sample(void) {
  uint16_t raw;
  EmberStatus status = halRequestAdcData(ADC_USER_APP, &raw);
  if (status == EMBER_ADC_CONVERSION_DONE) {
    unsigned channel = step & 3;
    int16_t corrected = raw - offset;
    int32_t product = (int32_t)(150000u * corrected);
    int32_t value = span ? product / span : 0;
    if ((uint32_t)value - 50000u <= 700000u)
      sums[channel] += value;
    else
      invalid |= 1u << channel;
    if (++step == 400) {
      for (unsigned i = 0; i < 4; ++i) {
        neo_adc[i] = invalid & (1u << i) ? 0 : (sums[i] / 100) * 4;
        sums[i] = 0;
      }
      ++neo_adc_batches;
      step = invalid = 0;
      calibrate();
    }
  } else if (status != EMBER_ADC_NO_CONVERSION_PENDING)
    return;
  convert(step & 3);
}

void neo_peripherals_init(void) {
  // Relay clear sequence at 0x08019e88 and backlight off at 0x08024384.
  GPIO_PACLR = 0x40;
  GPIO_PACLR = 0x80;
  GPIO_PBCLR = 0x10;
  GPIO_PBCFGH = (GPIO_PBCFGH & ~15u) | 1;
  halCommonDelayMilliseconds(125);
  GPIO_PCCFGH = (GPIO_PCCFGH & 0xffff0f0f) | 0x4080;
  GPIO_PCSET = 0x20;
  neo_refresh_clock();
  GPIO_PBCFGH &= 0xffff000f;
  GPIO_PCCFGL &= 0xffffff0f;
  halInternalInitAdc();
  calibrate();
  convert(0);
  last_tick = halCommonGetInt16uMillisecondTick();
}

void neo_peripherals_service(void) {
  uint16_t now = halCommonGetInt16uMillisecondTick();
  if ((uint16_t)(now - last_tick) >= 25) {
    last_tick = now;
    sample();
  }
}

// 0x08019eb2..0x08019f28. The power-up path has cleared both pins.
void neo_relays(unsigned mask) {
  static uint8_t latched;
  for (unsigned i = 0; i < 2; i++) {
    unsigned bit = 1u << i;
    if ((latched ^ mask) & bit) {
      if (mask & bit)
        GPIO_PASET = bit << 6;
      else
        GPIO_PACLR = bit << 6;
    }
  }
  latched = mask;
}
