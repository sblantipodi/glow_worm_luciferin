/*
  Esp8266DmaLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

#pragma once

#if defined(ESP8266)
#include "LedColor.h"
#include <stddef.h>

/** Single WS2812B or SK6812 strip on the ESP8266 I2S data output. */
namespace Esp8266DmaLedDriver {
  constexpr uint8_t dataPin = 3;

  /**
   * Allocates one editable frame and its SLC DMA representation, then enables
   * I2S on GPIO3. UART0 cannot receive data on that pin while the strip is active.
   * @param count physical LED count
   * @param rgbw true for SK6812 RGBW, false for WS2812B RGB
   * @return false if already active, the count is zero or an allocation fails
   */
  bool begin(uint16_t count, bool rgbw);

  /** @return True when DMA has finished reading the previous frame and its reset data. */
  bool canShow();

  /**
   * Marks the editable frame dirty independently of the encoded frame in flight.
   * @param index zero-based LED index
   * @param pixelSize number of ordered bytes to write
   * @return writable bytes, or nullptr for an inactive strip, invalid index or format mismatch
   */
  uint8_t *pixel(uint16_t index, size_t pixelSize);

  /**
   * Reads the editable frame without requesting a transmission.
   * @param index zero-based LED index
   * @return stored color converted to RGB, or black for an unavailable pixel
   */
  LedColor::Rgb getPixel(uint16_t index);

  /** @return Nominal UDP transfer budget in microseconds including reset, or zero when inactive. */
  uint32_t transferTimeUs();

  /**
   * Waits for the encoded buffer, then submits the pending frame asynchronously.
   * On a DMA error or timeout, resets the peripheral and keeps the edits for a retry.
   * @return true for an accepted or unchanged frame, false if inactive or recovery was needed
   */
  bool show();

  /**
   * Drains or aborts the last transfer, stops SLC and I2S, restores UART0 RX
   * on GPIO3 and frees the strip. Safe to call before initialization.
   */
  void end();
}
#endif
