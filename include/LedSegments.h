/*
  LedSegments.h - Glow Worm Luciferin for Firefly Luciferin
  All in one Bias Lighting system for PC

  Copyright © 2020 - 2027  Davide Perini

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
#elif CONFIG_IDF_TARGET_ESP32
#define LUCIFERIN_I2S_PARALLEL_SUPPORTED
#elif CONFIG_IDF_TARGET_ESP32S3
#define LUCIFERIN_LCD_PARALLEL_SUPPORTED
#endif
#endif

#if defined(LUCIFERIN_PARLIO_SUPPORTED) || defined(LUCIFERIN_I2S_PARALLEL_SUPPORTED) || defined(LUCIFERIN_LCD_PARALLEL_SUPPORTED)
#define LUCIFERIN_PARALLEL_LED_SUPPORTED
#endif

#include <stdint.h>

// GPIO value used to disable optional hardware, including unused strip outputs.
constexpr uint8_t GPIO_DISABLED = 255;

namespace LedPins {
  /**
   * Checks a single-strip or status output before driving the GPIO.
   * @param pin physical GPIO for RMT, DotStar or the ESP32 status pixel
   * @param owner optional persistent Arduino GPIO tag identifying the caller's own output
   * @return true for a usable output free of protected buses and flash wiring
   */
  bool canDrive(uint8_t pin, const char *owner = nullptr);
}

#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
#include <ArduinoJson.h>

/** Contiguous logical LED ranges, with one physical GPIO per active segment. */
struct LedSegments {
  static constexpr uint8_t capacity = 8;
  static constexpr const char *settingsKey = "segments";

  struct Segment {
    uint8_t gpio = GPIO_DISABLED;
    uint16_t start = 0;
    uint16_t stop = 0; ///< Exclusive end.
  };

  Segment outputs[capacity]{};
  uint8_t count = 1;
  static LedSegments configured;
  static uint64_t activePins; ///< GPIOs currently owned by the parallel LED driver.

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

#if CONFIG_IDF_TARGET_ESP32 && defined(TARGET_GLOWWORMLUCIFERINFULL)
  /**
   * Appends the RMII GPIO lists for web form validation, leaving empty lists for unused IDs.
   * @param profiles empty array indexed by Ethernet device number, starting with Ethernet off
   */
  static void writeRmiiPins(JsonArray profiles);
#endif

  /**
   * Includes current LED outputs and excludes native USB pins when CDC is enabled at boot.
   * valid() checks the Ethernet configuration submitted with the segments.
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
   * @param settings proposed network configuration when saving, or null to check live
   *                 peripheral ownership after releasing the old driver
   * @return true if the entire frame can be sent in parallel
   */
  bool valid(uint16_t ledCount, JsonObjectConst settings = {}) const;
};
#endif
