/*
  RmtLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "driver/RmtLedDriver.h"

#if defined(ARDUINO_ARCH_ESP32)
#include "LedSegments.h"
#include <driver/gpio.h>
#include <driver/rmt_tx.h>
#include <esp_heap_caps.h>
#include <soc/soc_caps.h>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <new>

namespace RmtLedDriver {
namespace {
constexpr uint32_t resolutionHz = 40000000;
constexpr uint32_t tickNs = 1000000000 / resolutionHz;
constexpr size_t queueDepth = 4;
constexpr int timeoutMs = 3000; // Even 65535 RGBW pixels take less than 2.7 s.
constexpr uint8_t firstBit = 0x80;

// Preserve the pulses and the fixed 50 us low symbol actually sent by the former RMT encoder.
constexpr rmt_symbol_word_t zeroSymbol = {{400 / tickNs, 1, 850 / tickNs, 0}};
constexpr rmt_symbol_word_t oneSymbol = {{800 / tickNs, 1, 450 / tickNs, 0}};
constexpr uint32_t resetUs = 50;
constexpr uint16_t halfResetTicks = resetUs * (resolutionHz / 1000000) / 2;
constexpr rmt_symbol_word_t resetSymbol = {{halfResetTicks, 0, halfResetTicks, 0}};

enum class TxState : uint8_t { Disabled, Enabled, Stopping };

struct Strip {
  rmt_channel_handle_t channel;
  rmt_encoder_handle_t encoder;
  uint8_t *sending;
  uint16_t count;
  uint8_t channels;
  gpio_num_t gpio;
  TxState state = TxState::Disabled;
  bool dirty;
};

Strip *strip = nullptr;

/** @return True only while the current strip accepts frames and pixel access. */
bool active() {
  return strip && strip->state == TxState::Enabled;
}

/** @return Editable pixel bytes allocated immediately after the active strip header. */
uint8_t *pixels() {
  return reinterpret_cast<uint8_t *>(strip + 1);
}

/**
 * Encodes complete bytes MSB first, directly into the RMT hardware or DMA buffer.
 * If the last byte fills a block exactly, the next callback emits only the reset.
 * @param data immutable snapshot passed to rmt_transmit
 * @param size snapshot length in bytes
 * @param written symbols already generated for this transaction
 * @param available writable symbols in this invocation
 * @param symbols destination supporting aligned word writes
 * @param done set once the low reset symbol has been written
 * @param arg unused encoder context
 * @return symbols written, or zero when more space is needed
 */
size_t IRAM_ATTR encodeFrame(const void *data, size_t size, size_t written, size_t available,
                             rmt_symbol_word_t *symbols, bool *done, void *arg) {
  (void)arg;
  const auto *bytes = static_cast<const uint8_t *>(data);
  volatile rmt_symbol_word_t *output = symbols;
  size_t offset = written / CHAR_BIT;
  size_t used = 0;
  while (offset < size && available - used >= CHAR_BIT) {
    const uint8_t value = bytes[offset++];
    for (uint8_t mask = firstBit; mask; mask >>= 1) {
      output[used++].val = (value & mask) ? oneSymbol.val : zeroSymbol.val;
    }
  }
  if (offset == size && used < available) {
    output[used++].val = resetSymbol.val;
    *done = true;
  }
  return used;
}

/**
 * Opens one channel with a large refill window to tolerate radio interrupts.
 * On chips without DMA, try smaller reservations if other channels own blocks.
 * @return ESP_OK with the channel stored in the strip, or the allocation error
 */
esp_err_t openChannel() {
  rmt_tx_channel_config_t config{};
  config.gpio_num = strip->gpio;
  config.clk_src = RMT_CLK_SRC_DEFAULT;
  config.resolution_hz = resolutionHz;
  config.trans_queue_depth = queueDepth;
#if SOC_RMT_SUPPORT_DMA
  constexpr size_t dmaSymbols = 512;
  config.flags.with_dma = true;
  config.mem_block_symbols = dmaSymbols;
  return rmt_new_tx_channel(&config, &strip->channel);
#else
#if CONFIG_IDF_TARGET_ESP32
  constexpr uint8_t maxBlocks = 8;
#elif CONFIG_IDF_TARGET_ESP32S2
  constexpr uint8_t maxBlocks = 4;
#else
  constexpr uint8_t maxBlocks = 2; // C3, C5 and C6
#endif
  for (uint8_t blocks = maxBlocks; blocks; --blocks) {
    config.mem_block_symbols = blocks * SOC_RMT_MEM_WORDS_PER_CHANNEL;
    const esp_err_t result = rmt_new_tx_channel(&config, &strip->channel);
    if (result != ESP_ERR_NOT_FOUND) return result;
  }
  return ESP_ERR_NOT_FOUND;
#endif
}
}

/**
 * Allocates the editable frame and transmit snapshot, then enables RMT.
 * @param pin physical data GPIO
 * @param count physical LED count
 * @param rgbw true for four channels per LED
 * @return ESP_OK on success or an error for pending teardown, invalid arguments,
 *         insufficient memory or unavailable hardware
 */
esp_err_t begin(uint8_t pin, uint16_t count, bool rgbw) {
  if (strip) return ESP_ERR_INVALID_STATE;
  if (!count || !LedPins::canDrive(pin)) return ESP_ERR_INVALID_ARG;
  const uint8_t channels = rgbw ? sizeof(LedColor::Rgbw) : sizeof(LedColor::Rgb);
  const size_t bytes = count * channels;
  void *storage = calloc(1, sizeof(Strip) + bytes);
  if (!storage) return ESP_ERR_NO_MEM;
  strip = new (storage) Strip{};
  strip->gpio = static_cast<gpio_num_t>(pin);
  strip->count = count;
  strip->channels = channels;
  strip->dirty = true;
  // Only the ISR's snapshot needs internal RAM. The SDK owns the DMA symbols.
  strip->sending = static_cast<uint8_t *>(heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
  esp_err_t result = strip->sending ? openChannel() : ESP_ERR_NO_MEM;
  if (result == ESP_OK) {
    rmt_simple_encoder_config_t config{};
    config.callback = encodeFrame;
    config.min_chunk_size = CHAR_BIT;
    result = rmt_new_simple_encoder(&config, &strip->encoder);
  }
  if (result == ESP_OK) result = rmt_enable(strip->channel);
  if (result == ESP_OK) strip->state = TxState::Enabled;
  else end();
  return result;
}

/** @return True if the active strip can submit a new frame without waiting. */
bool canShow() {
  return active() && rmt_tx_wait_all_done(strip->channel, 0) == ESP_OK;
}

/**
 * Marks the editable frame dirty on a valid write request.
 * @param index zero-based pixel index
 * @param pixelSize requested bytes per pixel
 * @return writable bytes, or nullptr for an inactive strip, invalid index or format
 */
uint8_t *pixel(uint16_t index, size_t pixelSize) {
  if (!active() || index >= strip->count || strip->channels != pixelSize) return nullptr;
  strip->dirty = true;
  return pixels() + index * pixelSize;
}

/**
 * Reads a pixel from the active editable frame.
 * @param index zero-based pixel index
 * @return ordered color converted to RGB, or black for an unavailable pixel
 */
LedColor::Rgb getPixel(uint16_t index) {
  if (!active() || index >= strip->count) return {};
  const uint8_t *value = pixels() + index * strip->channels;
  if (strip->channels == sizeof(LedColor::Rgb)) return LedColor::readRgb(value);
  return LedColor::toRgb(LedColor::readRgbw(value));
}

/** @return Wire budget in microseconds, or zero during shutdown so streaming can retry setup. */
uint32_t transferTimeUs() {
  if (!active()) return 0;
  // Retain the conservative UDP scheduling allowances independently of the encoded reset.
  constexpr uint32_t byteUs = 10;
  constexpr uint32_t rgbResetUs = 300;
  constexpr uint32_t rgbwResetUs = 80;
  const uint32_t allowance = strip->channels == sizeof(LedColor::Rgb) ? rgbResetUs : rgbwResetUs;
  return strip->count * strip->channels * byteUs + allowance;
}

/**
 * Waits for the previous frame before submitting an immutable snapshot.
 * @return ESP_OK for an accepted or unchanged frame, ESP_ERR_INVALID_STATE
 *         for an inactive strip, or the RMT error with pending edits retained
 */
esp_err_t show() {
  if (!active()) return ESP_ERR_INVALID_STATE;
  if (!strip->dirty) return ESP_OK;
  esp_err_t result = rmt_tx_wait_all_done(strip->channel, timeoutMs);
  if (result != ESP_OK) return result;
  const size_t bytes = strip->count * strip->channels;
  memcpy(strip->sending, pixels(), bytes);
  const rmt_transmit_config_t config{};
  result = rmt_transmit(strip->channel, strip->encoder, strip->sending, bytes, &config);
  if (result == ESP_OK) strip->dirty = false;
  return result;
}

/**
 * Immediately retires the old pixel layout, then drains and releases the channel.
 * A failed wait or disable leaves the channel and buffers intact for another end().
 * @return ESP_OK after release or if already inactive, otherwise the RMT error
 */
esp_err_t end() {
  if (!strip) return ESP_OK;
  if (strip->state != TxState::Disabled) {
    strip->state = TxState::Stopping;
    esp_err_t result = rmt_tx_wait_all_done(strip->channel, timeoutMs);
    if (result != ESP_OK) return result;
    result = rmt_disable(strip->channel);
    if (result != ESP_OK) return result;
    strip->state = TxState::Disabled;
  }
  if (strip->channel) {
    const esp_err_t result = rmt_del_channel(strip->channel);
    if (result != ESP_OK) return result;
    strip->channel = nullptr;
    gpio_reset_pin(strip->gpio);
  }
  if (strip->encoder) {
    const esp_err_t result = rmt_del_encoder(strip->encoder);
    if (result != ESP_OK) return result;
    strip->encoder = nullptr;
  }
  heap_caps_free(strip->sending);
  free(strip);
  strip = nullptr;
  return ESP_OK;
}
} // namespace RmtLedDriver
#endif
