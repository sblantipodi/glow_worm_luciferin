/*
  Esp8266UartLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "driver/Esp8266UartLedDriver.h"

#if defined(ESP8266)
#include <Arduino.h>
#include <esp8266_peri.h>
#include <uart.h>
#include <new>
#include <stdlib.h>

namespace Esp8266UartLedDriver {
namespace {
constexpr uint32_t baudRate = 3200000;
constexpr uint8_t charsPerByte = 4;
constexpr uint8_t bitsPerChar = 8; // One start bit, six data bits and one stop bit.
constexpr uint32_t byteUs = charsPerByte * bitsPerChar * 1000000UL / baudRate;
constexpr uint16_t rgbResetUs = 50;
constexpr uint16_t rgbwResetUs = 80;
constexpr uint32_t stallTimeoutUs = 2000; // A full FIFO normally drains in 320 us.
constexpr uint8_t fifoLimit = UART_TX_FIFO_SIZE - 1; // Same full threshold as the ESP8266 core.
constexpr uint8_t pairMask = 0x03;

// The inverted start and stop bits supply the first high and last low sample.
// UART sends the six data bits LSB first. LED pairs 00, 01, 10 and 11 use
// four samples per bit, 1000 for zero and 1110 for one.
constexpr uint8_t pairToUart[] = {0b110111, 0b000111, 0b110100, 0b000100};

struct Strip {
  uint32_t queuedAtUs;
  uint16_t waitUs;
  uint16_t count;
  uint8_t channels;
  bool dirty;
};

Strip *strip = nullptr;

/** @return Ordered RGB or RGBW bytes stored directly after the strip header. */
uint8_t *pixels() {
  return reinterpret_cast<uint8_t *>(strip + 1);
}

/** @return Low interval required by the former 800 Kbps RGB or SK6812 RGBW output. */
uint16_t resetUs() {
  return strip->channels == sizeof(LedColor::Rgb) ? rgbResetUs : rgbwResetUs;
}

/** @return UART1 characters in the TX FIFO, excluding the active shift register. */
inline uint8_t queuedChars() {
  return static_cast<uint8_t>(U1S >> USTXC);
}

/**
 * Waits for the last characters and the reset interval, allowing Wi-Fi to run.
 * @return false if UART1 fails to drain within the timeout
 */
bool waitForIdle() {
  const uint32_t start = micros();
  while (!canShow()) {
    if (micros() - start >= stallTimeoutUs) return false;
    yield();
  }
  return true;
}

/**
 * Feeds whole LED bytes into UART1 without yielding mid-frame or replacing the
 * interrupt handler shared with UART0. Keep this loop in IRAM even when
 * the compiler would inline it into the flash-resident show() function.
 * @param data ordered channel bytes
 * @param size number of channel bytes
 * @return false if the FIFO stops accepting data
 */
bool IRAM_ATTR __attribute__((noinline)) feedFifo(const uint8_t *data, size_t size) {
  constexpr uint8_t refillLimit = fifoLimit - charsPerByte;
  for (size_t i = 0; i < size; ++i) {
    if (queuedChars() > refillLimit) {
      const uint32_t start = micros();
      while (queuedChars() > refillLimit) {
        if (micros() - start >= stallTimeoutUs) return false;
      }
    }
    const uint8_t value = data[i];
    U1F = pairToUart[value >> 6];
    U1F = pairToUart[(value >> 4) & pairMask];
    U1F = pairToUart[(value >> 2) & pairMask];
    U1F = pairToUart[value & pairMask];
  }
  return true;
}
}

bool begin(uint16_t count, bool rgbw) {
  if (strip || !count) return false;
  const uint8_t channels = rgbw ? sizeof(LedColor::Rgbw) : sizeof(LedColor::Rgb);
  void *storage = calloc(1, sizeof(Strip) + count * channels);
  if (!storage) return false;
  Serial1.begin(baudRate, SERIAL_6N1, SERIAL_TX_ONLY, dataPin);
  if (!Serial1) {
    free(storage);
    return false;
  }
  U1C0 |= 1U << UCTXI;
  strip = new (storage) Strip{};
  strip->count = count;
  strip->channels = channels;
  strip->dirty = true;
  // Switching to inverted TX can produce a leading pulse. Latch it before the first frame.
  strip->queuedAtUs = micros();
  strip->waitUs = resetUs();
  return true;
}

bool canShow() {
  return strip && micros() - strip->queuedAtUs >= strip->waitUs && queuedChars() == 0;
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
  if (!strip) return 0;
  // Keep the existing conservative UDP allowance for WS2812B.
  constexpr uint32_t rgbAllowanceUs = 300;
  const uint32_t allowance = strip->channels == sizeof(LedColor::Rgb) ? rgbAllowanceUs : rgbwResetUs;
  return strip->count * strip->channels * byteUs + allowance;
}

bool show() {
  if (!strip) return false;
  if (!strip->dirty) return true;
  if (!waitForIdle()) return false;
  const bool sent = feedFifo(pixels(), strip->count * strip->channels);
  // Count the character in the shift register and round the remaining wire time up.
  const uint32_t remaining = queuedChars() + 1;
  strip->queuedAtUs = micros();
  strip->waitUs = (remaining * byteUs + charsPerByte - 1) / charsPerByte + resetUs();
  if (sent) strip->dirty = false;
  return sent;
}

void end() {
  if (!strip) return;
  waitForIdle();
  Serial1.end();
  free(strip);
  strip = nullptr;
}
} // namespace Esp8266UartLedDriver
#endif
