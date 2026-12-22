/*
  Esp8266BitBangLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "driver/Esp8266BitBangLedDriver.h"

#if defined(ESP8266)
#include "LedSegments.h"
#include <Arduino.h>
#include <esp8266_peri.h>
#include <interrupts.h>
#include <new>
#include <stdlib.h>

namespace Esp8266BitBangLedDriver {
namespace {
constexpr uint8_t rtcPin = 16;
constexpr uint8_t firstBit = 0x80;
constexpr uint8_t maxAttempts = 4;
constexpr uint32_t bitRate = 800000;
constexpr uint32_t cyclesPerUs = F_CPU / 1000000;
constexpr uint32_t loopCycles = 4; // Account for the cycle counter comparison and branch.
constexpr uint32_t bitCycles = F_CPU / bitRate - loopCycles;
constexpr uint32_t zeroHighCycles = cyclesPerUs * 400 / 1000 - loopCycles;
constexpr uint32_t oneHighCycles = cyclesPerUs * 800 / 1000 - loopCycles;
constexpr uint32_t rgbGapCycles = 45 * cyclesPerUs - loopCycles;
constexpr uint32_t rgbwGapCycles = 75 * cyclesPerUs - loopCycles;
constexpr uint32_t rgbResetUs = 300;
constexpr uint32_t rgbwResetUs = 80;

struct Strip {
  uint32_t endedAtUs;
  uint16_t count;
  uint8_t channels;
  uint8_t pin;
  bool dirty;
};

Strip *strip = nullptr;

/** @return Ordered RGB or RGBW bytes stored directly after the strip header. */
uint8_t *pixels() {
  return reinterpret_cast<uint8_t *>(strip + 1);
}

/** @return Required low interval after a frame or aborted attempt, in microseconds. */
uint32_t resetUs() {
  return strip->channels == sizeof(LedColor::Rgb) ? rgbResetUs : rgbwResetUs;
}

/**
 * Drives one frame MSB first. Restore the caller's interrupt level after every
 * complete pixel so Wi-Fi and serial interrupts can run while the line is low.
 * Unsigned cycle differences remain valid across the counter wrap.
 * @param data ordered channel bytes for the strip
 * @param count number of complete pixels
 * @param channels bytes per pixel
 * @param pin validated data GPIO
 * @return false with the output low if an interrupt gap could latch a partial frame
 */
bool IRAM_ATTR __attribute__((noinline)) sendFrame(const uint8_t *data, uint16_t count,
                                                   uint8_t channels, uint8_t pin) {
  volatile uint32_t *set = &GPOS;
  volatile uint32_t *clear = &GPOC;
  uint32_t high = 1U << pin;
  uint32_t low = high;
  if (pin == rtcPin) {
    // GPIO16 has a single read/write register. Preserve its other bits outside the pulse loop.
    set = clear = &GP16O;
    low = GP16O & ~1U;
    high = low | 1U;
  }
  const uint32_t maxGap = channels == sizeof(LedColor::Rgb) ? rgbGapCycles : rgbwGapCycles;
  uint32_t previous = ESP.getCycleCount() - bitCycles;
  for (uint16_t i = 0; i < count; ++i) {
    esp8266::InterruptLock lock;
    if (i && ESP.getCycleCount() - previous > maxGap) return false;
    for (uint8_t channel = 0; channel < channels; ++channel) {
      const uint8_t value = *data++;
      for (uint8_t mask = firstBit; mask; mask >>= 1) {
        const uint32_t highCycles = (value & mask) ? oneHighCycles : zeroHighCycles;
        uint32_t start;
        do {
          start = ESP.getCycleCount();
        } while (start - previous < bitCycles);
        *set = high;
        while (ESP.getCycleCount() - start < highCycles) {}
        *clear = low;
        previous = start;
      }
    }
  }
  return true;
}
}

bool begin(uint8_t pin, uint16_t count, bool rgbw) {
  if (strip || !count || !LedPins::canDrive(pin)) return false;
  const uint8_t channels = rgbw ? sizeof(LedColor::Rgbw) : sizeof(LedColor::Rgb);
  void *storage = calloc(1, sizeof(Strip) + count * channels);
  if (!storage) return false;
  strip = new (storage) Strip{};
  strip->count = count;
  strip->channels = channels;
  strip->pin = pin;
  strip->dirty = true;
  pinMode(pin, OUTPUT);
  digitalWrite(pin, LOW);
  strip->endedAtUs = micros();
  return true;
}

bool canShow() {
  return strip && micros() - strip->endedAtUs >= resetUs();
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
  constexpr uint32_t byteUs = 8 * 1000000UL / bitRate;
  return strip ? strip->count * strip->channels * byteUs + resetUs() : 0;
}

bool show() {
  if (!strip) return false;
  if (!strip->dirty) return true;
  for (uint8_t attempt = 0; attempt < maxAttempts; ++attempt) {
    while (!canShow()) yield();
    const bool sent = sendFrame(pixels(), strip->count, strip->channels, strip->pin);
    strip->endedAtUs = micros();
    if (sent) {
      strip->dirty = false;
      return true;
    }
  }
  return false;
}

void end() {
  if (!strip) return;
  while (!canShow()) yield();
  pinMode(strip->pin, INPUT);
  free(strip);
  strip = nullptr;
}
} // namespace Esp8266BitBangLedDriver
#endif
