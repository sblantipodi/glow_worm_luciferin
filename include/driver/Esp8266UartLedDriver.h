/*
  Esp8266UartLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

/** Single WS2812B or SK6812 strip on UART1. UART0 remains available for streaming. */
namespace Esp8266UartLedDriver {
  constexpr uint8_t dataPin = 2;

  /**
   * Allocates one black frame and enables inverted UART1 TX on GPIO2.
   * @param count physical LED count
   * @param rgbw true for SK6812 RGBW, false for WS2812B RGB
   * @return false if already active, the count is zero or allocation or UART setup fails
   */
  bool begin(uint16_t count, bool rgbw);

  /** @return True when UART1 has finished sending and the strip has latched the previous frame. */
  bool canShow();

  /**
   * Marks the frame dirty and locates a pixel for writing.
   * @param index zero-based LED index
   * @param pixelSize number of ordered bytes to write
   * @return writable bytes, or nullptr for an inactive strip, invalid index or format mismatch
   */
  uint8_t *pixel(uint16_t index, size_t pixelSize);

  /**
   * Reads the editable frame without requesting a transmission.
   * @param index zero-based LED index
   * @return the ordered color converted to RGB, or black for an unavailable pixel
   */
  LedColor::Rgb getPixel(uint16_t index);

  /** @return UDP transfer budget in microseconds including the reset allowance, or zero if inactive. */
  uint32_t transferTimeUs();

  /**
   * Waits for the previous reset and feeds the UART1 FIFO, leaving the last
   * characters to drain in hardware. Retains pending edits on timeout.
   * @return true for an accepted or unchanged frame, false if inactive or stalled
   */
  bool show();

  /**
   * Drains the last frame before releasing GPIO2 and freeing the strip.
   * Forces UART1 off if the FIFO stalls. Safe to call before initialization.
   */
  void end();
}
#endif
