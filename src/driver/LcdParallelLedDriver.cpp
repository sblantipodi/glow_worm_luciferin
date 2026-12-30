/*
  LcdParallelLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "driver/LcdParallelLedDriver.h"

#ifdef LUCIFERIN_LCD_PARALLEL_SUPPORTED
#include <algorithm>
#include <array>
#include <driver/gpio.h>
#include <esp32-hal-periman.h>
#include <esp_attr.h>
#include <esp_heap_caps.h>
#include <esp_intr_alloc.h>
#include <esp_private/esp_gpio_reserve.h>
#include <esp_private/gdma.h>
#include <esp_private/periph_ctrl.h>
#include <esp_rom_gpio.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <hal/dma_types.h>
#include <hal/gdma_channel.h>
#include <hal/lcd_ll.h>
#include <soc/gpio_sig_map.h>
#include <soc/interrupts.h>
#include <stdlib.h>
#include <string.h>

namespace LcdParallelLedDriver {
namespace {
constexpr int lcdGroup = 0;
constexpr unsigned busWidth = 8;
constexpr uint32_t sourceHz = 240000000;
constexpr uint32_t groupDivider = 5;
constexpr uint32_t ledBitRate = 800000;
constexpr uint32_t samplesPerBit = 4;
constexpr uint32_t sampleRateHz = samplesPerBit * ledBitRate;
constexpr uint32_t microsPerSecond = 1000000;
constexpr uint32_t rgbResetUs = 300;
constexpr uint32_t rgbwResetUs = 80;
constexpr uint32_t prefixUs = 5;
constexpr uint32_t fifoFillUs = 4;
constexpr uint32_t timeoutMarginUs = 10000;
constexpr size_t rgbChannels = 3;
constexpr size_t rgbwChannels = 4;
constexpr unsigned bitsPerByte = 8;
constexpr unsigned laneBits = LedSegments::capacity;
constexpr uint32_t laneMask = (1u << laneBits) - 1;
constexpr uint32_t dmaCaps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
// ESP32-S3 gdma_ll_tx_set_burst_size asserts on sizes other than 16, 32 or 64 bytes.
constexpr size_t dmaBurstBytes = 16;
constexpr size_t encodedByteSize = bitsPerByte * samplesPerBit;
constexpr size_t bytesPerBlock = DMA_DESCRIPTOR_BUFFER_MAX_SIZE_16B_ALIGNED / encodedByteSize;
static_assert(dmaBurstBytes == 16 || dmaBurstBytes == 32 || dmaBurstBytes == 64);
static_assert(encodedByteSize % dmaBurstBytes == 0);
static_assert(laneBits == busWidth, "One LCD data line per output");
static_assert(laneBits * bitsPerByte == 64, "Eight eight-lane samples fit one lookup word");
static_assert(samplesPerBit * busWidth == 32, "One LCD word per LED bit");
static_assert(sourceHz % (groupDivider * sampleRateHz) == 0);

struct Lane {
  size_t offset;
  size_t length;
};
Lane lanes[LedSegments::capacity]{};
size_t laneCount = 0;
size_t longestBytes = 0;
size_t blockCount = 0;
uint32_t wireTimeUs = 0;
uint8_t *lowSamples = nullptr;
dma_descriptor_t *editing = nullptr;
dma_descriptor_t *sending = nullptr;
intr_handle_t interrupt = nullptr;
StaticSemaphore_t completionStorage;
SemaphoreHandle_t completion = nullptr;
portMUX_TYPE txLock = portMUX_INITIALIZER_UNLOCKED;
int64_t deadlineUs = 0;

gdma_channel_handle_t txChannel = nullptr;
bool dmaConnected = false;
bool lcdOwned = false;
uint64_t outputMask = 0;
uint8_t *colors = nullptr;
size_t channels = 0;
size_t colorBytes = 0;

/**
 * Converts a low interval to bytes on the eight-bit LCD bus.
 * @param us duration in microseconds
 * @return Number of samples, rounded up to a whole GDMA burst
 */
constexpr size_t lowBytes(uint32_t us) {
  const size_t samples = (uint64_t(us) * sampleRateHz + microsPerSecond - 1) / microsPerSecond;
  return (samples + dmaBurstBytes - 1) / dmaBurstBytes * dmaBurstBytes;
}
static_assert(lowBytes(prefixUs) <= lowBytes(rgbwResetUs) && lowBytes(rgbwResetUs) <= lowBytes(rgbResetUs));
static_assert(lowBytes(rgbResetUs) <= DMA_DESCRIPTOR_BUFFER_MAX_SIZE_16B_ALIGNED);

/**
 * Builds a burst-aligned descriptor chain with whole color bytes in each data block.
 * The low prefix keeps LCD startup edges away from the first LED bit. Both
 * frames share the read-only low samples used for the prefix and reset.
 * @param frame receives the descriptor array, including on partial allocation
 * @param resetBytes length of the final low interval in LCD samples
 * @return false on allocation failure, leaving partial storage for freeFrame()
 */
bool allocateFrame(dma_descriptor_t *&frame, size_t resetBytes) {
  const size_t last = blockCount + 1;
  frame = static_cast<dma_descriptor_t *>(heap_caps_calloc(last + 1, sizeof(dma_descriptor_t), dmaCaps));
  if (!frame) return false;
  for (size_t i = 0; i <= last; ++i) {
    auto &node = frame[i];
    size_t size = i == 0 ? lowBytes(prefixUs) : resetBytes;
    node.buffer = lowSamples;
    if (i > 0 && i < last) {
      size = std::min(bytesPerBlock, longestBytes - (i - 1) * bytesPerBlock) * encodedByteSize;
      node.buffer = heap_caps_aligned_alloc(dmaBurstBytes, size, dmaCaps);
      if (!node.buffer) return false;
    }
    node.dw0.size = size;
    node.dw0.length = size;
    node.dw0.owner = DMA_DESCRIPTOR_BUFFER_OWNER_DMA;
    node.dw0.suc_eof = i == last;
    node.next = i == last ? nullptr : &frame[i + 1];
  }
  return true;
}

/**
 * Frees the private data blocks of a full or partially allocated frame.
 * @param frame stopped DMA chain to release and clear
 */
void freeFrame(dma_descriptor_t *&frame) {
  if (!frame) return;
  for (size_t i = 1; i <= blockCount; ++i) heap_caps_free(frame[i].buffer);
  heap_caps_free(frame);
  frame = nullptr;
}

/**
 * Expands the most significant bit first into the low bit of each lookup byte.
 * @return Lookup table for combining eight parallel LED bytes into one word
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
 * Encodes up to eight outputs in the free chain. LCD_CAM emits the low byte first, giving
 * 1000 for zero and 1100 for one at 3.2 MHz (312.5 and 625 ns high).
 * Inactive lanes stay low once their own final byte has been sent.
 */
void encodeFrame() {
  static constexpr auto spread = makeLaneBits();
  for (size_t block = 0; block < blockCount; ++block) {
    auto *out = static_cast<uint32_t *>(editing[block + 1].buffer);
    const size_t stop = std::min(longestBytes, (block + 1) * bytesPerBlock);
    for (size_t byte = block * bytesPerBlock; byte < stop; ++byte) {
      uint32_t active = 0;
      uint64_t data = 0;
      for (size_t lane = 0; lane < laneCount; ++lane) {
        if (byte >= lanes[lane].length) continue;
        active |= 1u << lane;
        data |= spread[colors[lanes[lane].offset + byte]] << lane;
      }
      for (unsigned bit = 0; bit < bitsPerByte; ++bit) {
        *out++ = active | (static_cast<uint32_t>(data & laneMask) << busWidth);
        data >>= laneBits;
      }
    }
  }
}

/**
 * Takes a reference to the shared LCD and camera clock. Resets the peripheral
 * only when no other driver uses it, leaving the LCD data phase stopped.
 * @return ESP_ERR_INVALID_STATE if LCD_CAM is busy, otherwise ESP_OK
 */
esp_err_t acquireLcd() {
  PERIPH_RCC_ACQUIRE_ATOMIC(PERIPH_LCD_CAM_MODULE, references) {
    if (references == 0) {
      lcd_ll_enable_bus_clock(lcdGroup, true);
      lcd_ll_reset_register(lcdGroup);
      lcdOwned = true;
    }
  }
  if (!lcdOwned) {
    PERIPH_RCC_RELEASE_ATOMIC(PERIPH_LCD_CAM_MODULE, references) {
      if (references == 0) lcd_ll_enable_bus_clock(lcdGroup, false);
    }
    return ESP_ERR_INVALID_STATE;
  }

  lcd_ll_enable_clock(&LCD_CAM, true);
  lcd_ll_select_clk_src(lcdGroup, LCD_CLK_SRC_PLL240M);
  lcd_ll_set_group_clock_coeff(lcdGroup, groupDivider, 1, 0);
  lcd_ll_set_pixel_clock_prescale(&LCD_CAM, sourceHz / (groupDivider * sampleRateHz));
  lcd_ll_reset(&LCD_CAM);
  lcd_ll_fifo_reset(&LCD_CAM);
  // One byte per parallel sample, with no external clock, command or dummy pins.
  lcd_ll_enable_rgb_mode(&LCD_CAM, false);
  lcd_ll_enable_auto_next_frame(&LCD_CAM, false);
  lcd_ll_enable_color_convert(&LCD_CAM, false);
  lcd_ll_set_dma_read_stride(&LCD_CAM, busWidth);
  lcd_ll_enable_swizzle(&LCD_CAM, false);
  lcd_ll_swap_dma_data_byte_order(&LCD_CAM, false);
  lcd_ll_reverse_dma_data_bit_order(&LCD_CAM, false);
  lcd_ll_set_blank_cycles(&LCD_CAM, 0, 0);
  lcd_ll_set_phase_cycles(&LCD_CAM, 0, 0, 1);
  lcd_ll_enable_output_always_on(&LCD_CAM, true);
  return ESP_OK;
}

/**
 * Reserves one AHB DMA transmitter, connects it to LCD_CAM and sets the
 * ESP32-S3 burst size used by the aligned frame buffers.
 * @return ESP_OK on success or a GDMA error. end() releases partial allocations.
 */
esp_err_t acquireDma() {
  gdma_channel_alloc_config_t config{};
  esp_err_t result = gdma_new_ahb_channel(&config, &txChannel, nullptr);
  if (result != ESP_OK) return result;
  result = gdma_connect(txChannel, GDMA_MAKE_TRIGGER(GDMA_TRIG_PERIPH_LCD, 0));
  if (result != ESP_OK) return result;
  dmaConnected = true;
  gdma_transfer_config_t transfer{};
  transfer.max_data_burst_size = dmaBurstBytes;
  result = gdma_config_transfer(txChannel, &transfer);
  if (result != ESP_OK) return result;
  gdma_strategy_config_t strategy{};
  strategy.owner_check = true;
  strategy.auto_update_desc = false;
  strategy.eof_till_data_popped = true;
  return gdma_apply_strategy(txChannel, &strategy);
}

/**
 * Routes LCD data bits 0 through count-1 to the configured segments.
 * @param segments validated GPIOs in logical strip order
 * @return ESP_OK on success or a GPIO error. Leaves unrelated reservations intact.
 */
esp_err_t attachOutputs(const LedSegments &segments) {
  uint64_t mask = 0;
  for (uint8_t i = 0; i < segments.count; ++i) mask |= 1ULL << segments.outputs[i].gpio;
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
  outputMask = mask;
  for (uint8_t i = 0; i < segments.count; ++i) {
    esp_rom_gpio_connect_out_signal(segments.outputs[i].gpio, LCD_DATA_OUT0_IDX + i, false, false);
  }
  return ESP_OK;
}

/**
 * Signals completion after LCD_CAM has clocked out the reset interval.
 * The GDMA EOF alone can occur while samples are still in the LCD FIFO.
 * @param context unused interrupt argument
 */
void IRAM_ATTR onTransferDone([[maybe_unused]] void *context) {
  BaseType_t wake = pdFALSE;
  portENTER_CRITICAL_ISR(&txLock);
  if (lcd_ll_get_interrupt_status(&LCD_CAM) & LCD_LL_EVENT_TRANS_DONE) {
    lcd_ll_clear_interrupt_status(&LCD_CAM, LCD_LL_EVENT_TRANS_DONE);
    xSemaphoreGiveFromISR(completion, &wake);
  }
  portEXIT_CRITICAL_ISR(&txLock);
  if (wake) portYIELD_FROM_ISR();
}

/**
 * Installs the completion interrupt before enabling the LCD event source.
 * @return ESP_OK on success or the interrupt allocator error
 */
esp_err_t enableCompletion() {
  completion = xSemaphoreCreateBinaryStatic(&completionStorage);
  lcd_ll_clear_interrupt_status(&LCD_CAM, LCD_LL_EVENT_TRANS_DONE);
  const esp_err_t result = esp_intr_alloc(ETS_LCD_CAM_INTR_SOURCE, ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL1,
                                           onTransferDone, nullptr, &interrupt);
  if (result == ESP_OK) {
    PERIPH_RCC_ATOMIC() {
      lcd_ll_enable_interrupt(&LCD_CAM, LCD_LL_EVENT_TRANS_DONE, true);
    }
  }
  return result;
}

/**
 * Waits only for the remaining frame time plus scheduling margin. On timeout
 * aborts the transaction and discards any completion racing the cancellation.
 * @return ESP_OK when idle, ESP_ERR_TIMEOUT after an abort, or a GDMA error
 *         with the deadline retained to prevent premature buffer reuse
 */
esp_err_t finishTransfer() {
  if (!deadlineUs) return ESP_OK;
  const int64_t remaining = deadlineUs - esp_timer_get_time();
  const TickType_t waitTicks = remaining > 0 ? pdMS_TO_TICKS(remaining / 1000) + 1 : 0;
  if (xSemaphoreTake(completion, waitTicks) == pdTRUE) {
    deadlineUs = 0;
    return ESP_OK;
  }
  lcd_ll_stop(&LCD_CAM);
  esp_err_t result = gdma_stop(txChannel);
  if (result != ESP_OK) return result;
  result = gdma_reset(txChannel);
  if (result != ESP_OK) return result;
  portENTER_CRITICAL(&txLock);
  lcd_ll_reset(&LCD_CAM);
  lcd_ll_fifo_reset(&LCD_CAM);
  lcd_ll_clear_interrupt_status(&LCD_CAM, LCD_LL_EVENT_TRANS_DONE);
  portEXIT_CRITICAL(&txLock);
  xSemaphoreTake(completion, 0);
  deadlineUs = 0;
  return ESP_ERR_TIMEOUT;
}
}

esp_err_t begin(const LedSegments &segments, bool rgbw) {
  if (lcdOwned) return ESP_ERR_INVALID_STATE;
  if (segments.count < 2 || segments.count > LedSegments::capacity) return ESP_ERR_INVALID_ARG;
  const uint16_t ledCount = segments.outputs[segments.count - 1].stop;
  if (!segments.valid(ledCount)) return ESP_ERR_INVALID_ARG;
  if (perimanGetPinBusType(segments.outputs[0].gpio) != ESP32_BUS_TYPE_INIT) return ESP_ERR_INVALID_STATE;

  esp_err_t result = acquireLcd();
  if (result != ESP_OK) return result;
  channels = rgbw ? rgbwChannels : rgbChannels;
  colorBytes = ledCount * channels;
  longestBytes = 0;
  for (size_t i = 0; i < segments.count; ++i) {
    const auto &segment = segments.outputs[i];
    lanes[i] = {segment.start * channels, (segment.stop - segment.start) * channels};
    longestBytes = std::max(longestBytes, lanes[i].length);
  }
  const uint32_t resetUs = rgbw ? rgbwResetUs : rgbResetUs;
  const size_t resetBytes = lowBytes(resetUs);
  wireTimeUs = prefixUs + longestBytes * bitsPerByte * uint64_t(microsPerSecond) / ledBitRate + resetUs;
  blockCount = (longestBytes + bytesPerBlock - 1) / bytesPerBlock;
  colors = static_cast<uint8_t *>(calloc(colorBytes, 1));
  lowSamples = static_cast<uint8_t *>(heap_caps_aligned_calloc(dmaBurstBytes, 1, resetBytes, dmaCaps));
  if (!colors || !lowSamples || !allocateFrame(editing, resetBytes) || !allocateFrame(sending, resetBytes)) {
    result = ESP_ERR_NO_MEM;
  } else {
    result = acquireDma();
  }
  if (result == ESP_OK) result = enableCompletion();
  if (result == ESP_OK) result = attachOutputs(segments);
  if (result == ESP_OK) {
    laneCount = segments.count;
    return ESP_OK;
  }
  const esp_err_t cleanup = end();
  return cleanup == ESP_OK ? result : cleanup;
}

bool canShow() {
  return laneCount && (!deadlineUs || uxSemaphoreGetCount(completion) || esp_timer_get_time() >= deadlineUs);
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
  esp_err_t result = finishTransfer();
  if (result != ESP_OK) return result;
  result = gdma_reset(txChannel);
  if (result != ESP_OK) return result;
  lcd_ll_reset(&LCD_CAM);
  lcd_ll_fifo_reset(&LCD_CAM);
  result = gdma_start(txChannel, reinterpret_cast<intptr_t>(editing));
  if (result != ESP_OK) return result;
  std::swap(editing, sending);
  // Prefill the LCD FIFO before the first data cycle.
  esp_rom_delay_us(fifoFillUs);
  deadlineUs = esp_timer_get_time() + wireTimeUs + timeoutMarginUs;
  lcd_ll_start(&LCD_CAM);
  return ESP_OK;
}

/**
 * Stops exposing the current pixel layout during shutdown. If DMA remains
 * active, keep its buffers and GPIO reservations until a later call can drain it.
 * @return ESP_OK on success or the transfer or teardown error
 */
esp_err_t end() {
  if (!lcdOwned) return ESP_OK;
  esp_err_t drained = finishTransfer();
  if (deadlineUs) {
    laneCount = 0;
    return drained;
  }
  if (laneCount) {
    memset(colors, 0, colorBytes);
    esp_err_t blank = show();
    if (blank == ESP_OK) blank = finishTransfer();
    laneCount = 0;
    if (deadlineUs) return blank;
    if (drained == ESP_OK) drained = blank;
  }
  lcd_ll_stop(&LCD_CAM);
  if (interrupt) {
    PERIPH_RCC_ATOMIC() {
      lcd_ll_enable_interrupt(&LCD_CAM, LCD_LL_EVENT_TRANS_DONE, false);
    }
    const esp_err_t detached = esp_intr_free(interrupt);
    if (detached != ESP_OK) return detached;
    interrupt = nullptr;
  }
  if (completion) {
    vSemaphoreDelete(completion);
    completion = nullptr;
  }
  for (int pin = 0; pin < SOC_GPIO_PIN_COUNT && outputMask; ++pin) {
    const uint64_t bit = 1ULL << pin;
    if (!(outputMask & bit)) continue;
    const esp_err_t result = gpio_reset_pin(static_cast<gpio_num_t>(pin));
    if (result != ESP_OK) return result;
    esp_gpio_revoke(bit);
    outputMask &= ~bit;
  }
  if (dmaConnected) {
    const esp_err_t result = gdma_disconnect(txChannel);
    if (result != ESP_OK) return result;
    dmaConnected = false;
  }
  if (txChannel) {
    const esp_err_t result = gdma_del_channel(txChannel);
    if (result != ESP_OK) return result;
    txChannel = nullptr;
  }
  lcd_ll_enable_clock(&LCD_CAM, false);
  PERIPH_RCC_RELEASE_ATOMIC(PERIPH_LCD_CAM_MODULE, references) {
    if (references == 0) lcd_ll_enable_bus_clock(lcdGroup, false);
  }
  lcdOwned = false;
  free(colors);
  colors = nullptr;
  freeFrame(editing);
  freeFrame(sending);
  heap_caps_free(lowSamples);
  lowSamples = nullptr;
  return drained;
}
}
#endif
