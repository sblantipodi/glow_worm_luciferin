/*
  I2sParallelLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

#ifdef LUCIFERIN_I2S_PARALLEL_SUPPORTED
#include <esp_err.h>

/** Parallel WS2812B and SK6812 outputs on classic ESP32, owned by the firmware loop. */
namespace I2sParallelLedDriver {
  /**
   * Reserves I2S0, its interrupt and the segment GPIOs. Allocates the initially
   * black strip and two DMA chains sharing a low reset tail.
   * @param segments contiguous layout with two to eight outputs
   * @param rgbw true for SK6812 RGBW, false for WS2812B RGB
   * @return ESP_OK on success or an ESP-IDF error for invalid pins, busy resources
   *         or allocation failure. Call end() before changing the layout.
   */
  esp_err_t begin(const LedSegments &segments, bool rgbw);

  /** @return True when the previous DMA transfer and FIFO drain have completed. */
  bool canShow();

  /**
   * Locates the ordered color bytes in the logical strip.
   * @param index zero-based LED index across all segments
   * @return Writable pixel bytes, or nullptr if disabled or out of bounds
   */
  uint8_t *pixel(uint16_t index);

  /** @return Wire time in microseconds including reset, or zero when disabled. */
  uint32_t transferTimeUs();

  /**
   * Encodes into the free frame while DMA sends its predecessor. Waits only
   * for the previous frame before submitting the new frame asynchronously.
   * @return ESP_OK on submission, ESP_ERR_INVALID_STATE if unavailable,
   *         ESP_ERR_TIMEOUT or ESP_FAIL if the previous transfer stalled or failed
   */
  esp_err_t show();

  /**
   * Drains pending DMA, blanks all outputs and releases pins, interrupt,
   * I2S0 and buffers. A timed-out transfer is aborted before freeing memory.
   * @return ESP_OK if already stopped or released cleanly, otherwise the transmission
   *         or peripheral release error. A failed release can be retried.
   */
  esp_err_t end();
}
#endif
