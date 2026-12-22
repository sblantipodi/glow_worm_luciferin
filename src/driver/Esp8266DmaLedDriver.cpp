/*
  Esp8266DmaLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
  All in one Bias Lighting system for PC

  Copyright © 2020 - 2026  Davide Perini

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

#include "driver/Esp8266DmaLedDriver.h"

#if defined(ESP8266)
#include <Arduino.h>
#include <esp8266_peri.h>
#include <slc_register.h>
#include <new>
#include <stdlib.h>

namespace Esp8266DmaLedDriver {
namespace {
constexpr uint32_t samplesPerBit = 3;
constexpr uint32_t zeroSymbol = 0b100;
constexpr uint32_t oneSymbol = 0b110;
constexpr uint8_t firstBit = 0x80;
constexpr uint32_t bitsPerByte = 8;
constexpr uint32_t bitsPerWord = sizeof(uint32_t) * bitsPerByte;
constexpr uint32_t byteUs = 10;
constexpr uint32_t rgbResetUs = 300;
constexpr uint32_t rgbwResetUs = 80;
// Closest supported sample rate at or below 2.4 MHz, matching the original clock search.
constexpr uint32_t clockDivisor = 17;
constexpr uint32_t bitClockDivisor = 4;
constexpr uint32_t fifoDrainUs = 2000;
constexpr uint32_t timeoutMarginUs = 5000;

constexpr uint32_t lengthShift = 12;
constexpr uint32_t dmaOwnsBlock = 1U << 31;
constexpr uint32_t signalEof = 1U << 30;
constexpr size_t maxBlockBytes = ((1U << lengthShift) - 1) & ~(sizeof(uint32_t) - 1);
constexpr uint32_t clearSlcEvents = 0xffffffff;
constexpr uint32_t clearI2sEvents = 0x3f;

// SLC reads three 32-bit words. Both the allocated size and valid length are 12 bits.
struct Descriptor {
  uint32_t control;
  uint32_t *buffer;
  Descriptor *next;
};
static_assert(sizeof(Descriptor) == 3 * sizeof(uint32_t), "Unexpected SLC descriptor layout");

struct IdleLoop {
  Descriptor head;
  Descriptor gate;
};

struct Strip {
  IdleLoop idle[2];
  Descriptor *frame;
  uint32_t *encoded;
  uint16_t count;
  uint16_t lastBlock;
  uint8_t channels;
  uint8_t activeLoop;
  bool inFlight;
  bool dirty;
};

Strip *strip = nullptr;

/** @return Ordered RGB or RGBW bytes immediately following the strip header. */
uint8_t *pixels() {
  return reinterpret_cast<uint8_t *>(strip + 1);
}

/** @return Required low interval for the configured strip in microseconds. */
uint32_t resetUs() {
  return strip->channels == sizeof(LedColor::Rgb) ? rgbResetUs : rgbwResetUs;
}

/**
 * Rounds up a payload or reset interval to complete I2S words.
 * @param bytes unpadded length
 * @return length in bytes, aligned to a 32-bit word
 */
constexpr size_t alignBytes(size_t bytes) {
  return (bytes + sizeof(uint32_t) - 1) & ~(sizeof(uint32_t) - 1);
}

/**
 * Packs the ordered color bytes MSB first, with three samples per LED bit.
 * At most 48 bits are pending at once. Padding in the last word stays low.
 * @param input editable channel bytes
 * @param size number of input bytes
 * @param output aligned buffer of at least alignBytes(size * samplesPerBit) bytes
 */
void encodeFrame(const uint8_t *input, size_t size, uint32_t *output) {
  uint64_t pending = 0;
  unsigned bits = 0;
  for (size_t i = 0; i < size; ++i) {
    uint32_t expanded = 0;
    for (uint8_t mask = firstBit; mask; mask >>= 1) {
      expanded = (expanded << samplesPerBit) | ((input[i] & mask) ? oneSymbol : zeroSymbol);
    }
    pending = (pending << (bitsPerByte * samplesPerBit)) | expanded;
    bits += bitsPerByte * samplesPerBit;
    if (bits >= bitsPerWord) {
      bits -= bitsPerWord;
      *output++ = static_cast<uint32_t>(pending >> bits);
    }
  }
  if (bits) *output = static_cast<uint32_t>(pending << (bitsPerWord - bits));
}

/**
 * Creates one SLC buffer descriptor without an end-of-frame event.
 * @param buffer aligned source in data RAM
 * @param bytes valid word-aligned length up to maxBlockBytes
 * @param next following link, set before handing the chain to SLC
 * @return descriptor owned by the DMA engine
 */
Descriptor block(uint32_t *buffer, uint32_t bytes, Descriptor *next) {
  return {dmaOwnsBlock | (bytes << lengthShift) | bytes, buffer, next};
}

/**
 * Builds a single chain for data and zero reset padding, plus two independent
 * idle loops. Both loops reuse the first permanent zero word of the reset.
 * @param dataBytes padded length of the encoded strip in bytes
 * @param totalBytes data and reset bytes combined
 */
void buildChain(size_t dataBytes, size_t totalBytes) {
  uint32_t *zero = strip->encoded + dataBytes / sizeof(uint32_t);
  for (auto &loop : strip->idle) {
    loop.head = block(zero, sizeof(uint32_t), &loop.gate);
    loop.gate = block(zero, sizeof(uint32_t), &loop.head);
  }
  size_t offset = 0;
  for (size_t i = 0; i <= strip->lastBlock; ++i) {
    const size_t remaining = totalBytes - offset;
    const size_t bytes = remaining < maxBlockBytes ? remaining : maxBlockBytes;
    Descriptor *next = i == strip->lastBlock ? nullptr : strip->frame + i + 1;
    strip->frame[i] = block(strip->encoded + offset / sizeof(uint32_t), bytes, next);
    offset += bytes;
  }
  strip->frame[strip->lastBlock].control |= signalEof;
}

/** Halts the transmitter and resets both SLC links before reusing or freeing their storage. */
void stopHardware() {
  SLCIE = 0;
  I2SIE = 0;
  I2SC &= ~(I2STXS | I2SRXS);
  I2SFC &= ~I2SDE;
  SLCRXL = SLCRXLE;
  SLCTXL = SLCTXLE;
  SLCC0 |= SLCRXLR | SLCTXLR;
  SLCRXL = 0;
  SLCTXL = 0;
  SLCC0 &= ~(SLCRXLR | SLCTXLR);
  I2SC = I2SRST;
  I2SC = 0;
  SLCIC = clearSlcEvents;
  I2SIC = clearI2sEvents;
}

/**
 * Starts I2S in the first idle loop after allocation or a stalled transfer.
 * Only DATA is routed to a pin. SLC's RX link feeds I2S TX, while its unused
 * TX link still needs a valid address. Raw EOF status requires no interrupt handler.
 */
void startHardware() {
  I2S_CLK_ENABLE();
  stopHardware();
  strip->activeLoop = 0;
  strip->inFlight = false;
  for (auto &loop : strip->idle) loop.gate.next = &loop.head;
  pinMode(dataPin, FUNCTION_1);

  SLCC0 = (SLCC0 & ~(SLCMM << SLCM)) | (1U << SLCM);
  SLCRXDC = (SLCRXDC | SLCBINR | SLCBTNR) & ~(SLCBRXFE | SLCBRXEM | SLCBRXFM);
  SLCTXL = reinterpret_cast<uintptr_t>(&strip->idle[1].head) & SLC_TXLINK_DESCADDR_MASK;
  SLCRXL = reinterpret_cast<uintptr_t>(&strip->idle[0].head) & SLC_RXLINK_DESCADDR_MASK;
  SLCTXL |= SLCTXLS;
  SLCRXL |= SLCRXLS;

  I2SFC &= ~((I2STXFMM << I2STXFM) | (I2SRXFMM << I2SRXFM));
  I2SFC |= I2SDE;
  I2SCC &= ~((I2STXCMM << I2STXCM) | (I2SRXCMM << I2SRXCM));
  I2SC = I2SRF | I2SMR | I2SRSM | I2SRMS | (bitClockDivisor << I2SBD) | (clockDivisor << I2SCD);
  I2SC |= I2STXS;
  delayMicroseconds(resetUs());
}

/**
 * Waits for the final descriptor, yielding while SLC reads the encoded buffer.
 * @return false on a descriptor error or timeout, with the buffer still reserved
 */
bool waitForDma() {
  const uint32_t start = micros();
  const uint32_t timeoutUs = transferTimeUs() * 2 + timeoutMarginUs;
  while (!canShow()) {
    if ((SLCIR & SLCIRXDER) || micros() - start >= timeoutUs) return false;
    yield();
  }
  strip->inFlight = false;
  return true;
}

/** Frees all allocations after hardware shutdown or an incomplete allocation. */
void releaseBuffers() {
  free(strip->frame);
  free(strip->encoded);
  free(strip);
  strip = nullptr;
}
}

bool begin(uint16_t count, bool rgbw) {
  if (strip || !count) return false;
  const uint8_t channels = rgbw ? sizeof(LedColor::Rgbw) : sizeof(LedColor::Rgb);
  const size_t pixelBytes = count * channels;
  const size_t dataBytes = alignBytes(pixelBytes * samplesPerBit);
  const size_t resetBytes = alignBytes((rgbw ? rgbwResetUs : rgbResetUs) * samplesPerBit / byteUs);
  const size_t totalBytes = dataBytes + resetBytes;
  const size_t blocks = (totalBytes + maxBlockBytes - 1) / maxBlockBytes;

  void *storage = calloc(1, sizeof(Strip) + pixelBytes);
  if (!storage) return false;
  strip = new (storage) Strip{};
  strip->encoded = static_cast<uint32_t *>(calloc(1, totalBytes));
  strip->frame = static_cast<Descriptor *>(malloc(blocks * sizeof(Descriptor)));
  if (!strip->encoded || !strip->frame) {
    releaseBuffers();
    return false;
  }
  strip->count = count;
  strip->channels = channels;
  strip->lastBlock = blocks - 1;
  strip->dirty = true;
  buildChain(dataBytes, totalBytes);
  startHardware();
  return true;
}

bool canShow() {
  if (!strip) return false;
  const uint32_t events = SLCIR;
  return !(events & SLCIRXDER) && (!strip->inFlight || (events & SLCIRXEOF));
}

uint8_t *pixel(uint16_t index, size_t pixelSize) {
  if (!strip || index >= strip->count || strip->channels != pixelSize) return nullptr;
  strip->dirty = true;
  return pixels() + index * pixelSize;
}

LedColor::Rgb getPixel(uint16_t index) {
  if (!strip || index >= strip->count) return {};
  const uint8_t *value = pixels() + index * strip->channels;
  if (strip->channels == sizeof(LedColor::Rgb)) return LedColor::readRgb(value);
  return LedColor::toRgb(LedColor::readRgbw(value));
}

uint32_t transferTimeUs() {
  return strip ? strip->count * strip->channels * byteUs + resetUs() : 0;
}

bool show() {
  if (!strip) return false;
  if (!strip->dirty) return true;
  if (!waitForDma()) {
    startHardware();
    return false;
  }
  encodeFrame(pixels(), strip->count * strip->channels, strip->encoded);

  // Publish one complete frame between two different idle loops. Even if the
  // firmware is busy with Wi-Fi after EOF, DMA cannot replay the frame.
  IdleLoop &current = strip->idle[strip->activeLoop];
  strip->activeLoop ^= 1;
  IdleLoop &next = strip->idle[strip->activeLoop];
  next.gate.next = &next.head;
  strip->frame[strip->lastBlock].next = &next.head;
  SLCIC = SLCIRXEOF;
  strip->inFlight = true;
  __atomic_store_n(&current.gate.next, strip->frame, __ATOMIC_RELEASE);
  strip->dirty = false;
  return true;
}

void end() {
  if (!strip) return;
  if (strip->inFlight && waitForDma()) {
    // EOF frees the DMA buffer before the I2S FIFO has finished shifting its contents.
    const uint32_t start = micros();
    while (micros() - start < fifoDrainUs) yield();
  }
  stopHardware();
  pinMode(dataPin, SPECIAL);
  releaseBuffers();
}
} // namespace Esp8266DmaLedDriver
#endif
