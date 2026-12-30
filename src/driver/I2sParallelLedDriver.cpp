/*
  I2sParallelLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "driver/I2sParallelLedDriver.h"

#ifdef LUCIFERIN_I2S_PARALLEL_SUPPORTED
#include <algorithm>
#include <array>
#include <driver/gpio.h>
#include <esp32-hal-periman.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_intr_alloc.h>
#include <esp_private/esp_gpio_reserve.h>
#include <esp_private/i2s_platform.h>
#include <esp_private/periph_ctrl.h>
#include <esp_rom_gpio.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <hal/i2s_ll.h>
#include <soc/gpio_sig_map.h>
#include <soc/i2s_reg.h>
#include <soc/interrupts.h>
#include <soc/lldesc.h>
#include <stdlib.h>
#include <string.h>

namespace I2sParallelLedDriver {
namespace {
constexpr int port = 0;
constexpr char owner[] = "Luciferin LEDs";
constexpr uint32_t sourceHz = 160000000;
// 160 MHz / (8 + 1/3) / 4 = 4.8 MHz BCK. LCD mode outputs one sample every two clocks.
constexpr uint32_t masterDivider = 8;
constexpr uint32_t masterFractionNumerator = 1;
constexpr uint32_t masterFractionDenominator = 3;
constexpr uint32_t bitClockDivider = 4;
constexpr uint32_t lcdClocksPerSample = 2;
constexpr uint32_t sampleRateHz = sourceHz * masterFractionDenominator /
    (masterDivider * masterFractionDenominator + masterFractionNumerator) / bitClockDivider / lcdClocksPerSample;
constexpr uint32_t samplesPerBit = 3;
constexpr uint32_t ledBitRate = 800000;
constexpr uint32_t microsPerSecond = 1000000;
constexpr uint32_t rgbResetUs = 300;
constexpr uint32_t rgbwResetUs = 80;
constexpr uint32_t timeoutMarginUs = 10000;
constexpr size_t rgbChannels = 3;
constexpr size_t rgbwChannels = 4;
constexpr unsigned sampleBits = 16;
constexpr unsigned bitsPerByte = 8;
constexpr unsigned laneBits = LedSegments::capacity;
constexpr uint32_t laneMask = (1u << laneBits) - 1;
constexpr uint32_t dmaCaps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
constexpr size_t encodedByteSize = bitsPerByte * samplesPerBit * sizeof(uint16_t);
constexpr size_t bytesPerBlock = LLDESC_MAX_NUM_PER_DESC / encodedByteSize;
constexpr uint32_t txInterrupts = I2S_OUT_TOTAL_EOF_INT_ENA | I2S_OUT_DSCR_ERR_INT_ENA;
static_assert(sampleRateHz == ledBitRate * samplesPerBit);
static_assert(laneBits * bitsPerByte == 64, "Eight eight-lane samples fit one lookup word");
static_assert(sampleBits * samplesPerBit * 2 == 96, "Three FIFO words per pair of LED bits");

struct Lane {
  size_t offset;
  size_t length;
  gpio_num_t gpio;
};
Lane lanes[LedSegments::capacity]{};
size_t laneCount = 0;
size_t channels = 0;
size_t colorBytes = 0;
size_t longestBytes = 0;
uint32_t wireTimeUs = 0;
uint8_t *colors = nullptr;
struct DmaBlock {
  lldesc_t descriptor;
  uint32_t *samples;
};
size_t blockCount = 0;
DmaBlock *editing = nullptr;
DmaBlock *sending = nullptr;
DMA_ATTR DmaBlock resetTail{};
intr_handle_t interrupt = nullptr;
StaticQueue_t completionQueue;
uint8_t completionStorage[sizeof(esp_err_t)];
QueueHandle_t completion = nullptr;
portMUX_TYPE txLock = portMUX_INITIALIZER_UNLOCKED;
bool inFlight = false;
bool portOwned = false;

/**
 * Allocates one frame in independently addressable DMA blocks. Each block
 * contains whole encoded color bytes and both chains share the low reset tail.
 * @param blocks receives the descriptor table, including on partial allocation
 * @return true on success. end() frees all blocks after an allocation failure.
 */
bool allocateFrame(DmaBlock *&blocks) {
  blocks = static_cast<DmaBlock *>(heap_caps_calloc(blockCount, sizeof(DmaBlock), dmaCaps));
  if (!blocks) return false;
  for (size_t i = 0; i < blockCount; ++i) {
    DmaBlock &block = blocks[i];
    const size_t size = std::min(bytesPerBlock, longestBytes - i * bytesPerBlock) * encodedByteSize;
    block.samples = static_cast<uint32_t *>(heap_caps_malloc(size, dmaCaps));
    if (!block.samples) return false;
    lldesc_setup_link(&block.descriptor, block.samples, size, false);
    block.descriptor.eof = 0;
    block.descriptor.qe.stqe_next = i + 1 < blockCount ? &blocks[i + 1].descriptor : &resetTail.descriptor;
  }
  return true;
}

/**
 * Releases a full or partially allocated frame after DMA has stopped.
 * @param blocks descriptor table to release and clear
 */
void freeFrame(DmaBlock *&blocks) {
  if (!blocks) return;
  for (size_t i = 0; i < blockCount; ++i) heap_caps_free(blocks[i].samples);
  heap_caps_free(blocks);
  blocks = nullptr;
}

/**
 * Expands the most significant bit first into the low bit of each lookup byte.
 * Shifting the result by the output index lets eight LED bytes share one word.
 * @return Lookup table of one lane's data bits in transmission order
 */
constexpr auto makeLaneBits() {
  std::array<uint64_t, 1u << bitsPerByte> table{};
  for (unsigned value = 0; value < table.size(); ++value) {
    for (unsigned bit = 0; bit < bitsPerByte; ++bit) {
      const uint64_t data = (value >> (bitsPerByte - 1 - bit)) & 1u;
      table[value] |= data << (bit * laneBits);
    }
  }
  return table;
}

/**
 * Interleaves the active outputs into 16-bit LCD samples. The ESP32 FIFO emits
 * the high half of each word first. Each bit uses three ticks (100 or 110),
 * giving high pulses of about 417 ns and 833 ns at 800 kbit/s. Short lanes
 * and the separate reset tail stay low. Only the free frame is written.
 * Each sample holds up to eight parallel outputs.
 */
void encodeFrame() {
  static constexpr auto spread = makeLaneBits();
  uint32_t *out = editing[0].samples;
  size_t nextBlock = bytesPerBlock;
  size_t block = 0;
  for (size_t byte = 0; byte < longestBytes; ++byte) {
    if (byte == nextBlock) {
      out = editing[++block].samples;
      nextBlock += bytesPerBlock;
    }
    uint32_t active = 0;
    uint64_t data = 0;
    for (size_t lane = 0; lane < laneCount; ++lane) {
      if (byte >= lanes[lane].length) continue;
      active |= 1u << lane;
      data |= spread[colors[lanes[lane].offset + byte]] << lane;
    }
    // Two bits form six consecutive samples: high, A, low, high, B, low.
    for (unsigned bit = 0; bit < bitsPerByte; bit += 2) {
      *out++ = (active << sampleBits) | static_cast<uint32_t>(data & laneMask);
      *out++ = active;
      *out++ = static_cast<uint32_t>((data >> laneBits) & laneMask) << sampleBits;
      data >>= 2 * laneBits;
    }
  }
}

/**
 * Configures the exclusively owned I2S0 as a 16-bit LCD master. The PLL
 * produces a 4.8 MHz bit clock and a 2.4 MHz parallel sample rate.
 */
void configurePort() {
  PERIPH_RCC_ATOMIC() {
    i2s_ll_reset_register(port);
    i2s_ll_enable_core_clock(&I2S0, true);
  }
  i2s_ll_tx_clk_set_src(&I2S0, I2S_CLK_SRC_PLL_160M);
  i2s_ll_set_raw_mclk_div(&I2S0, masterDivider, masterFractionDenominator, masterFractionNumerator);
  i2s_ll_tx_set_bck_div_num(&I2S0, bitClockDivider);
  i2s_ll_tx_enable_std(&I2S0);
  i2s_ll_enable_lcd(&I2S0, true);
  i2s_ll_tx_set_slave_mod(&I2S0, false);
  i2s_ll_tx_enable_msb_shift(&I2S0, false);
  i2s_ll_tx_enable_right_first(&I2S0, true);
  i2s_ll_tx_set_bits_mod(&I2S0, sampleBits);
  i2s_ll_tx_force_enable_fifo_mod(&I2S0, true);
  i2s_ll_tx_enable_mono_mode(&I2S0, true);
  constexpr unsigned rightToLeft = 1;
  I2S0.conf_chan.tx_chan_mod = rightToLeft;
  I2S0.conf1.tx_pcm_bypass = 1;
  I2S0.lc_conf.out_eof_mode = 1;
  // Both descriptor chains are immutable across transfers.
  I2S0.lc_conf.out_auto_wrback = 0;
  I2S0.int_ena.val = 0;
  I2S0.int_clr.val = UINT32_MAX;
  i2s_ll_tx_stop_on_fifo_empty(&I2S0, true);
  i2s_ll_enable_dma(&I2S0, true);
}

/**
 * Reserves the layout's data pins and connects the low bits of the LCD bus.
 * @param segments validated outputs in physical lane order
 * @return ESP_OK on success, otherwise a GPIO error with the reservation rolled back
 */
esp_err_t attachOutputs(const LedSegments &segments) {
  uint64_t mask = 0;
  for (size_t i = 0; i < segments.count; ++i) mask |= 1ULL << lanes[i].gpio;
  const uint64_t occupied = esp_gpio_reserve(mask) & mask;
  if (occupied) {
    esp_gpio_revoke(mask & ~occupied);
    return ESP_ERR_INVALID_STATE;
  }
  gpio_config_t outputs{};
  outputs.pin_bit_mask = mask;
  outputs.mode = GPIO_MODE_OUTPUT;
  const esp_err_t result = gpio_config(&outputs);
  if (result != ESP_OK) {
    esp_gpio_revoke(mask);
    return result;
  }
  laneCount = segments.count;
  // I2S0 drives DATA_OUT8 through DATA_OUT23 for 16-bit LCD samples.
  for (size_t i = 0; i < laneCount; ++i) {
    esp_rom_gpio_connect_out_signal(lanes[i].gpio, I2S0O_DATA_OUT8_IDX + i, false, false);
  }
  return ESP_OK;
}

/**
 * Reports completion or a descriptor fault to the firmware loop. The FIFO
 * may still contain reset samples when the last descriptor is consumed.
 * @param context unused interrupt argument
 */
void IRAM_ATTR onTransferDone([[maybe_unused]] void *context) {
  BaseType_t wake = pdFALSE;
  portENTER_CRITICAL_ISR(&txLock);
  const uint32_t status = I2S0.int_st.val & txInterrupts;
  if (status) {
    I2S0.int_ena.val = 0;
    I2S0.int_clr.val = status;
    const esp_err_t result = (status & I2S_OUT_DSCR_ERR_INT_ST) ? ESP_FAIL : ESP_OK;
    xQueueSendFromISR(completion, &result, &wake);
  }
  portEXIT_CRITICAL_ISR(&txLock);
  if (wake) portYIELD_FROM_ISR();
}

/** Stops DMA and clears pending events, including an interrupt racing a timeout. */
void resetTransmitter() {
  portENTER_CRITICAL(&txLock);
  I2S0.int_ena.val = 0;
  i2s_ll_tx_stop(&I2S0);
  i2s_ll_tx_stop_link(&I2S0);
  i2s_ll_tx_reset(&I2S0);
  i2s_ll_tx_reset_fifo(&I2S0);
  I2S0.int_clr.val = UINT32_MAX;
  portEXIT_CRITICAL(&txLock);
  inFlight = false;
}

/**
 * Waits for the DMA interrupt and the last LCD sample before reusing the bus.
 * Stops the transmitter on success, a stalled transfer or a descriptor fault.
 * @return ESP_OK when idle, ESP_ERR_TIMEOUT on a stall or ESP_FAIL on a DMA fault
 */
esp_err_t finishTransfer() {
  if (!inFlight) return ESP_OK;
  const uint32_t timeoutUs = wireTimeUs + timeoutMarginUs;
  const int64_t deadline = esp_timer_get_time() + timeoutUs;
  const TickType_t waitTicks = pdMS_TO_TICKS(timeoutUs / 1000) + 1;
  esp_err_t result;
  if (xQueueReceive(completion, &result, waitTicks) != pdTRUE) {
    result = ESP_ERR_TIMEOUT;
  }
  while (result == ESP_OK && !I2S0.state.tx_idle) {
    if (esp_timer_get_time() >= deadline) result = ESP_ERR_TIMEOUT;
  }
  resetTransmitter();
  if (result == ESP_ERR_TIMEOUT) xQueueReset(completion);
  return result;
}
}

esp_err_t begin(const LedSegments &segments, bool rgbw) {
  if (portOwned) return ESP_ERR_INVALID_STATE;
  if (segments.count < 2 || segments.count > LedSegments::capacity) return ESP_ERR_INVALID_ARG;
  const uint16_t ledCount = segments.outputs[segments.count - 1].stop;
  if (!segments.valid(ledCount)) return ESP_ERR_INVALID_ARG;
  // The caller must release the previous primary output before reconfiguring I2S0.
  if (perimanGetPinBusType(segments.outputs[0].gpio) != ESP32_BUS_TYPE_INIT) return ESP_ERR_INVALID_STATE;

  esp_err_t result = i2s_platform_acquire_occupation(I2S_CTLR_HP, port, owner);
  if (result != ESP_OK) return result;
  portOwned = true;
  channels = rgbw ? rgbwChannels : rgbChannels;
  colorBytes = ledCount * channels;
  longestBytes = 0;
  for (size_t i = 0; i < segments.count; ++i) {
    const auto &segment = segments.outputs[i];
    const size_t length = (segment.stop - segment.start) * channels;
    lanes[i] = {segment.start * channels, length, static_cast<gpio_num_t>(segment.gpio)};
    longestBytes = std::max(longestBytes, length);
  }

  const uint32_t resetUs = rgbw ? rgbwResetUs : rgbResetUs;
  const size_t resetSamples = resetUs * sampleRateHz / microsPerSecond;
  const size_t resetBytes = resetSamples * sizeof(uint16_t);
  wireTimeUs = longestBytes * bitsPerByte * uint64_t(microsPerSecond) / ledBitRate + resetUs;
  blockCount = (longestBytes + bytesPerBlock - 1) / bytesPerBlock;
  colors = static_cast<uint8_t *>(calloc(colorBytes, 1));
  resetTail.samples = static_cast<uint32_t *>(heap_caps_calloc(1, resetBytes, dmaCaps));
  if (!colors || !resetTail.samples || !allocateFrame(editing) || !allocateFrame(sending)) {
    result = ESP_ERR_NO_MEM;
  } else {
    lldesc_setup_link(&resetTail.descriptor, resetTail.samples, resetBytes, false);
    completion = xQueueCreateStatic(1, sizeof(esp_err_t), completionStorage, &completionQueue);
    configurePort();
    resetTransmitter();
    result = esp_intr_alloc(ETS_I2S0_INTR_SOURCE, ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL1,
                            onTransferDone, nullptr, &interrupt);
    if (result == ESP_OK) result = attachOutputs(segments);
  }
  if (result != ESP_OK) {
    const esp_err_t cleanup = end();
    return cleanup == ESP_OK ? result : cleanup;
  }
  return ESP_OK;
}

bool canShow() {
  return laneCount != 0 && (!inFlight || (uxQueueMessagesWaiting(completion) && I2S0.state.tx_idle));
}

uint8_t *pixel(uint16_t index) {
  const size_t offset = index * channels;
  return laneCount && offset < colorBytes ? colors + offset : nullptr;
}

uint32_t transferTimeUs() {
  return laneCount ? wireTimeUs : 0;
}

esp_err_t show() {
  if (!laneCount) return ESP_ERR_INVALID_STATE;
  encodeFrame();
  const esp_err_t previous = finishTransfer();
  if (previous != ESP_OK) return previous;
  std::swap(editing, sending);
  inFlight = true;
  I2S0.int_ena.val = txInterrupts;
  i2s_ll_tx_start_link(&I2S0, reinterpret_cast<uintptr_t>(&sending[0].descriptor));
  i2s_ll_tx_start(&I2S0);
  return ESP_OK;
}

esp_err_t end() {
  if (!portOwned) return ESP_OK;
  esp_err_t result = ESP_OK;
  if (laneCount) {
    result = finishTransfer();
    memset(colors, 0, colorBytes);
    esp_err_t blank = show();
    if (blank == ESP_OK) blank = finishTransfer();
    if (result == ESP_OK) result = blank;
    for (size_t i = 0; i < laneCount; ++i) {
      gpio_reset_pin(lanes[i].gpio);
      esp_gpio_revoke(1ULL << lanes[i].gpio);
    }
    laneCount = 0;
  }
  if (interrupt) {
    const esp_err_t detached = esp_intr_free(interrupt);
    if (detached != ESP_OK) return detached;
    interrupt = nullptr;
  }
  if (completion) {
    vQueueDelete(completion);
    completion = nullptr;
  }
  const esp_err_t released = i2s_platform_release_occupation(I2S_CTLR_HP, port);
  if (released != ESP_OK) return released;
  portOwned = false;
  free(colors);
  colors = nullptr;
  freeFrame(editing);
  freeFrame(sending);
  heap_caps_free(resetTail.samples);
  resetTail.samples = nullptr;
  return result;
}
}
#endif
