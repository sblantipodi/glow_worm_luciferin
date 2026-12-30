/*
  ParlioLedDriver.h - Glow Worm Luciferin for Firefly Luciferin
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

#ifdef LUCIFERIN_PARLIO_SUPPORTED
#include <esp_err.h>
#include <stddef.h>

/** Glow Worm's two to eight parallel LED outputs, owned by the firmware loop. */
namespace ParlioLedDriver {
  /**
   * Allocates the logical strip and two DMA frames, then enables the configured GPIOs.
   * Call end() before changing the layout.
   * @param segments two to eight validated physical outputs with the primary GPIO released
   * @param rgbw true for SK6812 RGBW, false for WS2812x RGB
   * @return ESP_OK on success, ESP_ERR_INVALID_STATE if active or the primary pin is busy,
   *         or an ESP-IDF error for invalid layouts, size or hardware setup failure
   */
  esp_err_t begin(const LedSegments &segments, bool rgbw);

  /**
   * Checks the TX completion flag without blocking.
   * @return true when the driver is enabled and DMA has released the frame
   */
  bool canShow();

  /**
   * Locates a logical pixel in the editable strip, independent of in-flight DMA.
   * @param index zero-based LED index across all active segments
   * @return ordered RGB or RGBW bytes, or nullptr if disabled or outside the active strip
   */
  uint8_t *pixel(uint16_t index);

  /**
   * Reports the duration of a parallel transfer including the common reset interval.
   * @return microseconds on the wire, or zero when PARLIO is inactive
   */
  uint32_t transferTimeUs();

  /**
   * Encodes all segments while the previous frame is in flight, then waits for
   * that transfer before starting the next one asynchronously.
   * @return ESP_OK when submitted, ESP_ERR_INVALID_STATE if disabled, or the wait or TX error
   */
  esp_err_t show();

  /**
   * Blanks all segments, drains the transfer and releases the TX unit and buffers.
   * A stalled frame is aborted after the timeout. A failed disable or delete can be retried.
   * @return ESP_OK if already stopped or released cleanly, otherwise the ESP-IDF error
   */
  esp_err_t end();
}
#endif
