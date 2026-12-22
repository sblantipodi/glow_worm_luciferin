/*
  BuiltInLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

#if defined(ARDUINO_ARCH_ESP32)
#include "LedColor.h"

/** Independent single-pixel status output on ESP32. */
namespace BuiltInLedDriver {
  /**
   * Drives one WS2812x status LED with a software-timed RGB frame.
   * Waits for reset outside the critical section and leaves the pin low.
   * @param pin physical GPIO distinct from strip and auxiliary outputs
   * @param color raw channels in the existing status LED order
   * @return false if the pin is unavailable or cannot be configured
   */
  bool show(uint8_t pin, LedColor::Rgb color);
}
#endif
