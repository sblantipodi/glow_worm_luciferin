/*
  LcdParallelLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

#include "LedSegments.h"

#ifdef LUCIFERIN_LCD_PARALLEL_SUPPORTED
#include <esp_err.h>

/** Parallel WS2812B and SK6812 outputs on ESP32-S3, owned by the firmware loop. */
namespace LcdParallelLedDriver {
  /**
   * Reserves LCD_CAM, its interrupt, a GDMA TX channel and the active data GPIOs.
   * Allocates an initially black logical strip and two DMA frames with a shared reset tail.
   * @param segments two to eight contiguous outputs with a released primary GPIO
   * @param rgbw true for SK6812 RGBW, false for WS2812B RGB
   * @return ESP_OK on success or an ESP-IDF error for an invalid layout,
   *         unavailable resources or failed setup. Call end() before reconfiguration.
   */
  esp_err_t begin(const LedSegments &segments, bool rgbw);

  /** @return True when a frame can be submitted or a stalled transfer can be recovered. */
  bool canShow();

  /**
   * Locates the ordered color bytes for an LED on the logical strip.
   * @param index zero-based LED index across all outputs
   * @return Writable channel bytes, or nullptr when inactive or out of bounds
   */
  uint8_t *pixel(uint16_t index);

  /**
   * @return Wire time in microseconds including the low prefix and reset, or zero when idle
   *         without a configured strip.
   */
  uint32_t transferTimeUs();

  /**
   * Encodes the logical strip while the previous frame is being sent. Waits only
   * for that frame to finish before starting the new asynchronous LCD transfer.
   * @return ESP_OK on submission, ESP_ERR_INVALID_STATE when disabled,
   *         ESP_ERR_TIMEOUT on a stalled transfer, or a GDMA error
   */
  esp_err_t show();

  /**
   * Drains pending output, blanks the strip and releases GPIOs, the interrupt,
   * GDMA, LCD_CAM and frame storage. Retains buffers if DMA cannot be stopped.
   * @return ESP_OK when idle or released cleanly, otherwise the transmission
   *         or ESP-IDF release error. A failed release can be retried.
   */
  esp_err_t end();
}
#endif
