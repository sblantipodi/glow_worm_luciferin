/*
  ParlioLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "driver/ParlioLedDriver.h"

#ifdef LUCIFERIN_PARLIO_SUPPORTED
#include <algorithm>
#include <array>
#include <atomic>
#include <driver/parlio_tx.h>
#include <esp32-hal-periman.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

namespace ParlioLedDriver {
namespace {
constexpr size_t twoLineBus = 2;
constexpr size_t fourLineBus = 4;
constexpr size_t eightLineBus = 8;
size_t dataLines = 0;
constexpr uint32_t ledBitRate = 800000;
constexpr uint32_t samplesPerBit = 4;
constexpr uint32_t sampleRateHz = samplesPerBit * ledBitRate;
constexpr uint32_t rgbResetUs = 300;
constexpr uint32_t rgbwResetUs = 80;
constexpr uint32_t microsPerSecond = 1000000;
constexpr size_t rgbChannels = 3;
constexpr size_t rgbwChannels = 4;
static_assert(CHAR_BIT == samplesPerBit * twoLineBus, "One byte per bit on the two-line bus");
static_assert(LedSegments::capacity <= eightLineBus && eightLineBus <= SOC_PARLIO_TX_UNIT_MAX_DATA_WIDTH);
constexpr size_t dmaAlignment = 32;
// C6 has a 16-bit byte counter. C5 and S31 have a 19-bit bit counter.
constexpr size_t wordBytes = sizeof(uint32_t);
constexpr size_t maxFrameBytes = UINT16_MAX / wordBytes * wordBytes;
constexpr int drainTimeoutMs = 150; // The largest frame at 3.2 MHz takes about 82 ms.

// Low samples leave first. Four ticks per bit give 312.5 ns and 625 ns high pulses.
constexpr uint32_t zeroSymbol = 1;

/**
 * Builds the waveform for one lane, with the most significant LED bit first.
 * @tparam width parallel data lines per sample
 * @return lookup table with one DMA word per group of four, two or one LED bits
 *         on buses with two, four or eight data lines, respectively
 */
template<size_t width>
constexpr auto makeWaveforms() {
  constexpr unsigned bits = (sizeof(uint32_t) * CHAR_BIT) / (samplesPerBit * width);
  constexpr uint32_t oneSymbol = zeroSymbol | (1u << width);
  std::array<uint32_t, 1u << bits> words{};
  for (size_t value = 0; value < words.size(); ++value) {
    for (unsigned bit = 0; bit < bits; ++bit) {
      const uint32_t symbol = (value & (1u << (bits - 1 - bit))) ? oneSymbol : zeroSymbol;
      words[value] |= symbol << (bit * samplesPerBit * width);
    }
  }
  return words;
}

struct Lane {
  size_t offset;
  size_t length;
};
Lane lanes[LedSegments::capacity]{};
size_t longest = 0;
size_t colorBytes = 0;
parlio_tx_unit_handle_t unit = nullptr;
uint8_t *colors = nullptr;
size_t channels = 0;
uint32_t *editing = nullptr;
uint32_t *sending = nullptr;
size_t transferBytes = 0;
enum class TxState { Disabled, Enabled, Stopping };
TxState state = TxState::Disabled;
std::atomic<bool> transmitting{false};

/**
 * Interleaves all active ranges into the free DMA frame. Exhausted and
 * unconnected lanes stay low. The zero-filled reset tail is never overwritten.
 * @tparam width two, four or eight lines, including any unused lines
 */
template<size_t width>
void encodeFrame() {
  static constexpr auto waveforms = makeWaveforms<width>();
  constexpr unsigned groupBits = (sizeof(uint32_t) * CHAR_BIT) / (samplesPerBit * width);
  constexpr unsigned groupMask = waveforms.size() - 1;
  uint32_t *out = editing;
  for (size_t i = 0; i < longest; ++i) {
    uint32_t words[CHAR_BIT / groupBits]{};
    for (size_t lane = 0; lane < width; ++lane) {
      if (i >= lanes[lane].length) continue;
      const uint8_t value = colors[lanes[lane].offset + i];
      for (unsigned group = 0; group < CHAR_BIT / groupBits; ++group) {
        const unsigned shift = CHAR_BIT - (group + 1) * groupBits;
        words[group] |= waveforms[(value >> shift) & groupMask] << lane;
      }
    }
    for (uint32_t word : words) *out++ = word;
  }
}

/**
 * Releases the DMA buffer to the firmware loop at the end of a transfer.
 * @param txUnit completed TX unit
 * @param event completion data, unused
 * @param context user context, unused
 * @return false because no higher-priority task was woken
 */
bool IRAM_ATTR onFrameDone([[maybe_unused]] parlio_tx_unit_handle_t txUnit,
                           [[maybe_unused]] const parlio_tx_done_event_data_t *event,
                           [[maybe_unused]] void *context) {
  transmitting.store(false, std::memory_order_release);
  return false;
}
}

esp_err_t begin(const LedSegments &segments, bool rgbw) {
  if (unit) return ESP_ERR_INVALID_STATE;
  if (segments.count < 2 || segments.count > LedSegments::capacity) return ESP_ERR_INVALID_ARG;
  const uint16_t ledCount = segments.outputs[segments.count - 1].stop;
  if (!segments.valid(ledCount)) return ESP_ERR_INVALID_ARG;
  if (perimanGetPinBusType(segments.outputs[0].gpio) != ESP32_BUS_TYPE_INIT) return ESP_ERR_INVALID_STATE;
  channels = rgbw ? rgbwChannels : rgbChannels;
  dataLines = twoLineBus;
  if (segments.count > fourLineBus) dataLines = eightLineBus;
  else if (segments.count > twoLineBus) dataLines = fourLineBus;
  colorBytes = ledCount * channels;
  longest = 0;
  for (size_t i = 0; i < dataLines; ++i) {
    const auto &segment = segments.outputs[i];
    lanes[i] = i < segments.count ? Lane{segment.start * channels, (segment.stop - segment.start) * channels} : Lane{};
    longest = std::max(longest, lanes[i].length);
  }
  const uint32_t resetUs = rgbw ? rgbwResetUs : rgbResetUs;
  const size_t resetBits = resetUs * ledBitRate / microsPerSecond;
  const size_t frameBytes = (longest * CHAR_BIT + resetBits) * dataLines / twoLineBus;
  if (frameBytes > maxFrameBytes) return ESP_ERR_INVALID_SIZE;
  transferBytes = (frameBytes + wordBytes - 1) / wordBytes * wordBytes;
  constexpr uint32_t caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
  colors = static_cast<uint8_t *>(calloc(colorBytes, 1));
  editing = static_cast<uint32_t *>(heap_caps_aligned_calloc(dmaAlignment, 1, transferBytes, caps));
  sending = static_cast<uint32_t *>(heap_caps_aligned_calloc(dmaAlignment, 1, transferBytes, caps));
  if (!colors || !editing || !sending) {
    end();
    return ESP_ERR_NO_MEM;
  }

  parlio_tx_unit_config_t config{};
  config.clk_src = PARLIO_CLK_SRC_DEFAULT;
  config.clk_in_gpio_num = GPIO_NUM_NC;
  config.clk_out_gpio_num = GPIO_NUM_NC;
  config.valid_gpio_num = GPIO_NUM_NC;
  config.output_clk_freq_hz = sampleRateHz;
  config.data_width = dataLines;
  for (auto &pin : config.data_gpio_nums) pin = GPIO_NUM_NC;
  for (uint8_t i = 0; i < segments.count; ++i) {
    config.data_gpio_nums[i] = static_cast<gpio_num_t>(segments.outputs[i].gpio);
  }
  config.bit_pack_order = PARLIO_BIT_PACK_ORDER_LSB;
  config.shift_edge = PARLIO_SHIFT_EDGE_POS;
  config.max_transfer_size = transferBytes;
  config.trans_queue_depth = 1;

  esp_err_t result = parlio_new_tx_unit(&config, &unit);
  if (result == ESP_OK) {
    parlio_tx_event_callbacks_t callbacks{};
    callbacks.on_trans_done = onFrameDone;
    result = parlio_tx_unit_register_event_callbacks(unit, &callbacks, nullptr);
  }
  if (result == ESP_OK) result = parlio_tx_unit_enable(unit);
  if (result != ESP_OK) {
    const esp_err_t cleanup = end();
    return cleanup == ESP_OK ? result : cleanup;
  }
  state = TxState::Enabled;
  return ESP_OK;
}

bool canShow() {
  return state == TxState::Enabled && !transmitting.load(std::memory_order_acquire);
}

uint8_t *pixel(uint16_t index) {
  const size_t offset = index * channels;
  return state == TxState::Enabled && offset < colorBytes ? colors + offset : nullptr;
}

uint32_t transferTimeUs() {
  if (state != TxState::Enabled) return 0;
  return transferBytes * CHAR_BIT * uint64_t(microsPerSecond) / (sampleRateHz * dataLines);
}

esp_err_t show() {
  if (state != TxState::Enabled) return ESP_ERR_INVALID_STATE;
  if (dataLines == twoLineBus) encodeFrame<twoLineBus>();
  else if (dataLines == fourLineBus) encodeFrame<fourLineBus>();
  else encodeFrame<eightLineBus>();
  // The ISR signals EOF before ESP-IDF recycles the transaction descriptor.
  const esp_err_t previous = parlio_tx_unit_wait_all_done(unit, drainTimeoutMs);
  if (previous != ESP_OK) return previous;
  parlio_transmit_config_t config{};
  config.flags.queue_nonblocking = true;
  transmitting.store(true, std::memory_order_release);
  const esp_err_t result = parlio_tx_unit_transmit(unit, editing, transferBytes * CHAR_BIT, &config);
  if (result == ESP_OK) {
    std::swap(editing, sending);
  } else {
    transmitting.store(false, std::memory_order_release);
  }
  return result;
}

esp_err_t end() {
  if (!unit && !colors && !editing && !sending) return ESP_OK;
  esp_err_t drained = ESP_OK;
  if (state == TxState::Enabled) {
    // Blank every output before releasing the GPIOs.
    memset(colors, 0, colorBytes);
    drained = show();
    if (drained == ESP_OK) drained = parlio_tx_unit_wait_all_done(unit, drainTimeoutMs);
    // A failed disable must not expose the old buffer to a new color mode.
    state = TxState::Stopping;
  }
  if (state == TxState::Stopping) {
    const esp_err_t stopped = parlio_tx_unit_disable(unit);
    if (stopped != ESP_OK) return stopped;
    state = TxState::Disabled;
  }
  if (unit) {
    const esp_err_t deleted = parlio_del_tx_unit(unit);
    if (deleted != ESP_OK) return deleted;
    unit = nullptr;
  }
  free(colors);
  colors = nullptr;
  heap_caps_free(editing);
  heap_caps_free(sending);
  editing = nullptr;
  sending = nullptr;
  transferBytes = 0;
  transmitting.store(false, std::memory_order_release);
  return drained;
}
}
#endif
