/*
  DotStarLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

#include "LedColor.h"

/** Synchronous two-wire DotStar output shared by ESP32 and ESP8266. */
namespace DotStarLedDriver {
  /**
   * Configures two software-driven pins and prepares an all-black frame.
   * @param dataPin physical data GPIO
   * @param clockPin physical clock GPIO
   * @param count number of LEDs on the single strip
   * @return false for an active strip, invalid pins, zero LEDs or allocation/setup failure
   */
  bool begin(uint8_t dataPin, uint8_t clockPin, uint16_t count);

  /** @return True when a strip is initialized. Transfers finish before show() returns. */
  bool canShow();

  /**
   * Updates one pixel and marks the frame for transmission, ignoring unavailable pixels.
   * @param index zero-based LED index
   * @param color already ordered and brightness-corrected RGB bytes
   */
  void setPixel(uint16_t index, LedColor::Rgb color);

  /**
   * Reads a pixel without requesting a new transmission.
   * @param index zero-based LED index
   * @return stored RGB bytes, or black if the pixel is unavailable
   */
  LedColor::Rgb getPixel(uint16_t index);

  /**
   * Clocks out a pending frame and leaves both GPIOs low. Skips unchanged frames.
   * @return false if no strip has been initialized
   */
  bool show();

  /** Releases the two pins and pixel storage. Safe to call before initialization. */
  void end();
}
