/*
  LedSegments.h - Glow Worm Luciferin for Firefly Luciferin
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
#include <sdkconfig.h>
#if CONFIG_IDF_TARGET_ESP32C5 || CONFIG_IDF_TARGET_ESP32C6 || CONFIG_IDF_TARGET_ESP32S31
#define LUCIFERIN_PARLIO_SUPPORTED
#endif
#endif

#include <stdint.h>

// GPIO value used to disable optional hardware, including unused strip outputs.
constexpr uint8_t GPIO_DISABLED = 255;

#ifdef LUCIFERIN_PARLIO_SUPPORTED
#include <ArduinoJson.h>

/** Contiguous logical LED ranges, with one physical GPIO per active segment. */
struct LedSegments {
  static constexpr uint8_t capacity = 4;
  static constexpr const char *settingsKey = "segments";

  struct Segment {
    uint8_t gpio = GPIO_DISABLED;
    uint16_t start = 0;
    uint16_t stop = 0; ///< Exclusive end.
  };

  Segment outputs[capacity]{};
  uint8_t count = 1;
  static LedSegments configured;

  /**
   * Reads the optional outputs from settings, skipping GPIO 255 and deriving the first range.
   * @param rows additional segments in logical order
   * @return true for a contiguous layout or empty settings, false for malformed ranges
   */
  bool read(JsonVariantConst rows);

  /**
   * Writes additional outputs to the settings document. Missing slots default to disabled.
   * @param settings destination for the segment array
   */
  void write(JsonDocument &settings) const;

  /**
   * Checks GPIO availability for the settings page, allowing the active strip pin.
   * @param pin requested data GPIO
   * @return true for an output free of known board and auxiliary pin conflicts
   */
  static bool selectable(int pin);

  /**
   * Resolves the current GPIO, color mode and strip length at initialization.
   * @param ledCount physical LED count after expansion
   * @return the configured layout or a single output if unavailable
   */
  static LedSegments forStrip(uint16_t ledCount);

  /**
   * Checks the configured data pins and range coverage.
   * @param ledCount total LEDs in the requested frame
   * @param checkOwnership check live peripheral ownership after releasing the old driver
   * @return true if the entire frame can be sent in parallel
   */
  bool valid(uint16_t ledCount, bool checkOwnership) const;
};
#endif
