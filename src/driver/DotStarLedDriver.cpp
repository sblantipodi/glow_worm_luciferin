/*
  DotStarLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "driver/DotStarLedDriver.h"
#include "LedSegments.h"
#include <Arduino.h>
#include <new>
#include <stdlib.h>
#if defined(ARDUINO_ARCH_ESP32)
#include <driver/gpio.h>
#include <esp32-hal-periman.h>
#endif

namespace DotStarLedDriver {
namespace {
constexpr uint8_t fullBrightness = 0xff;
constexpr uint8_t framePadding = 0x00;
constexpr uint8_t startBytes = 4;
constexpr uint8_t resetBytes = 4;
constexpr uint8_t ledsPerEndByte = 16;
constexpr uint8_t firstBit = 0x80;

struct Strip {
  uint16_t count;
  uint8_t data;
  uint8_t clock;
  bool dirty;
};

// Store the RGB bytes immediately after the strip metadata in one allocation.
Strip *strip = nullptr;

/** @return First ordered RGB byte of the initialized strip. */
uint8_t *pixels() {
  return reinterpret_cast<uint8_t *>(strip + 1);
}

/**
 * Shifts a byte most significant bit first, with data stable on each rising edge.
 * @param value frame byte to transmit
 */
void sendByte(uint8_t value) {
  for (uint8_t mask = firstBit; mask; mask >>= 1) {
    digitalWrite(strip->data, (value & mask) ? HIGH : LOW);
    digitalWrite(strip->clock, HIGH);
    digitalWrite(strip->clock, LOW);
  }
}

/**
 * Releases an owned output for reuse. ESP32 needs both the ESP-IDF reservation
 * and Arduino registration cleared. Leave the pin alone if its bus changed.
 * @param pin physical GPIO previously configured by this driver
 */
void releasePin(uint8_t pin) {
#if defined(ARDUINO_ARCH_ESP32)
  if (perimanGetPinBusType(pin) != ESP32_BUS_TYPE_GPIO) return;
  if (gpio_reset_pin(static_cast<gpio_num_t>(pin)) != ESP_OK) return;
  perimanClearPinBus(pin);
#else
  pinMode(pin, INPUT);
#endif
}
}

bool begin(uint8_t dataPin, uint8_t clockPin, uint16_t count) {
  if (strip || !count || dataPin == clockPin ||
      !LedPins::canDrive(dataPin) || !LedPins::canDrive(clockPin)) return false;

  void *storage = calloc(1, sizeof(Strip) + count * sizeof(LedColor::Rgb));
  if (!storage) return false;
  strip = new (storage) Strip{count, dataPin, clockPin, true};
  pinMode(clockPin, OUTPUT);
  pinMode(dataPin, OUTPUT);
#if defined(ARDUINO_ARCH_ESP32)
  if (perimanGetPinBusType(clockPin) != ESP32_BUS_TYPE_GPIO ||
      perimanGetPinBusType(dataPin) != ESP32_BUS_TYPE_GPIO) {
    end();
    return false;
  }
#endif
  digitalWrite(clockPin, LOW);
  digitalWrite(dataPin, LOW);
  return true;
}

bool canShow() {
  return strip != nullptr;
}

void setPixel(uint16_t index, LedColor::Rgb color) {
  if (!strip || index >= strip->count) return;
  LedColor::write(pixels() + index * sizeof(color), color);
  strip->dirty = true;
}

LedColor::Rgb getPixel(uint16_t index) {
  if (!strip || index >= strip->count) return {};
  return LedColor::readRgb(pixels() + index * sizeof(LedColor::Rgb));
}

bool show() {
  if (!strip) return false;
  if (!strip->dirty) return true;
  for (uint8_t i = 0; i < startBytes; ++i) sendByte(framePadding);
  const uint8_t *next = pixels();
  for (uint16_t i = 0; i < strip->count; ++i) {
    // Brightness was already applied in LedManager. Use the full five-bit level.
    sendByte(fullBrightness);
    sendByte(*next++);
    sendByte(*next++);
    sendByte(*next++);
  }
  // Keep the four reset bytes plus one extra clock bit for each pair of LEDs.
  const size_t endBytes = (strip->count + ledsPerEndByte - 1) / ledsPerEndByte;
  for (size_t i = 0; i < resetBytes + endBytes; ++i) sendByte(framePadding);
  digitalWrite(strip->data, LOW);
  strip->dirty = false;
  return true;
}

void end() {
  if (!strip) return;
  releasePin(strip->clock);
  releasePin(strip->data);
  free(strip);
  strip = nullptr;
}
} // namespace DotStarLedDriver
