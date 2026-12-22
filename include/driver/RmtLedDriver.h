/*
  RmtLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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
#include <esp_err.h>
#include <stddef.h>

/** Single WS2812x or SK6812 strip, owned by the firmware loop. */
namespace RmtLedDriver {
  /**
   * Allocates two black pixel buffers and enables one RMT TX channel.
   * Uses DMA when the chip supports it. Call end() before reconfiguring.
   * @param pin physical data GPIO
   * @param count number of physical LEDs
   * @param rgbw true for SK6812 RGBW, false for WS2812x RGB
   * @return ESP_OK on success or an ESP-IDF error for a busy driver, unavailable
   *         pin, empty strip, allocation failure or RMT setup failure
   */
  esp_err_t begin(uint8_t pin, uint16_t count, bool rgbw);

  /** @return true if the enabled channel has finished its previous frame, without waiting. */
  bool canShow();

  /**
   * Marks the editable frame dirty and locates a pixel for writing.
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
   * Waits for the previous frame before submitting a snapshot asynchronously.
   * Keeps pending edits on failure so a subsequent call can retry.
   * @return ESP_OK for an accepted or unchanged frame, otherwise the driver or timeout error
   */
  esp_err_t show();

  /**
   * Blocks frame and pixel access before draining the channel, releasing the GPIO
   * and freeing the encoder and buffers. On failure, call end() again to finish
   * teardown. The old strip stays unavailable and transferTimeUs() returns zero.
   * @return ESP_OK if stopped or already inactive, otherwise the ESP-IDF error
   */
  esp_err_t end();
}
#endif
