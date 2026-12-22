/*
  Esp8266BitBangLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

/** Software-timed one-wire strip on ESP8266, including the RTC output on GPIO16. */
namespace Esp8266BitBangLedDriver {
  /**
   * Allocates one black frame and drives the selected output low for the initial reset.
   * @param pin available GPIO selected for software output by LedManager
   * @param count physical LED count
   * @param rgbw true for SK6812 RGBW, false for WS2812B RGB
   * @return false if already active, the GPIO or count is invalid, or allocation fails
   */
  bool begin(uint8_t pin, uint16_t count, bool rgbw);

  /** @return True when the strip is initialized and the reset interval has elapsed. */
  bool canShow();

  /**
   * Marks the frame dirty and locates a pixel for writing.
   * @param index zero-based LED index
   * @param pixelSize number of ordered bytes to write
   * @return writable bytes, or nullptr for an inactive strip, invalid index or format mismatch
   */
  uint8_t *pixel(uint16_t index, size_t pixelSize);

  /**
   * Reads the ordered channels without requesting another transmission.
   * @param index zero-based LED index
   * @return stored color converted to RGB, or black for an unavailable pixel
   */
  LedColor::Rgb getPixel(uint16_t index);

  /** @return Nominal frame time in microseconds including reset, or zero when inactive. */
  uint32_t transferTimeUs();

  /**
   * Sends pending edits synchronously, allowing interrupts between pixels.
   * Retries the whole frame after an excessive gap and keeps edits pending on failure.
   * @return true for an unchanged or complete frame, false if inactive or all attempts fail
   */
  bool show();

  /** Waits for reset, returns the data pin to input mode and frees the frame if active. */
  void end();
}
#endif
