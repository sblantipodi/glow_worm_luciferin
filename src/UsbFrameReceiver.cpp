/*
  UsbFrameReceiver.cpp - Glow Worm Luciferin for Firefly Luciferin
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
#include "UsbFrameReceiver.h"
#include "UdpFrameReceiver.h" // Shared limit for RLE map entries
#include <stdlib.h>
#include <string.h>

namespace {
constexpr uint8_t prefix[] = {'D', 'P', 's', 'o', 'f', 't'};
constexpr size_t headerSize = sizeof(prefix) + 20;
constexpr size_t mapCountOffset = headerSize + 1;
constexpr size_t mapOffset = mapCountOffset + 1;

uint16_t ledCount(const uint8_t *header) {
  return uint16_t(uint16_t(header[sizeof(prefix)]) << 8 | header[sizeof(prefix) + 1]);
}

// The caller has already checked the prefix and buffered the full header.
bool validHeader(const uint8_t *header) {
  uint8_t checksum = 0x55;
  for (size_t i = sizeof(prefix); i < headerSize; ++i) checksum ^= header[i];
  return checksum == 0 && ledCount(header) != 0;
}

bool matchesPrefix(const uint8_t *bytes, size_t available) {
  const size_t compared = available < sizeof(prefix) ? available : sizeof(prefix);
  return memcmp(bytes, prefix, compared) == 0;
}

enum class Layout { Invalid, Incomplete, Valid };

// Use the same checks for a frame at the expected boundary and a possible
// restart inside a truncated frame. No RGB data is needed to validate the map.
Layout readLayout(const uint8_t *bytes, size_t available, size_t &rgb, size_t &length) {
  if (!matchesPrefix(bytes, available)) return Layout::Invalid;
  if (available <= headerSize) return Layout::Incomplete;
  if (!validHeader(bytes) || bytes[headerSize] > 1) return Layout::Invalid;

  const uint16_t physicalCount = ledCount(bytes);
  uint32_t leaders = physicalCount;
  size_t offset = mapCountOffset;
  if (bytes[headerSize] == 1) {
    if (available < mapOffset) return Layout::Incomplete;
    const uint8_t groups = bytes[mapCountOffset];
    if (groups == 0 || groups > RLE_GRP_MAP_SIZE) return Layout::Invalid;
    offset = mapOffset + 2u * groups;
    if (available < offset) return Layout::Incomplete;
    leaders = 0;
    uint32_t physical = 0;
    for (size_t i = mapOffset; i < offset; i += 2) {
      if (bytes[i] == 0 || bytes[i + 1] == 0) return Layout::Invalid;
      leaders += bytes[i];
      physical += uint32_t(bytes[i]) * bytes[i + 1];
    }
    if (physical != physicalCount) return Layout::Invalid;
  }
  rgb = offset;
  length = offset + 3u * leaders;
  return Layout::Valid;
}
}

UsbFrameReceiver::~UsbFrameReceiver() {
  free(data);
}

bool UsbFrameReceiver::Timing::fresh(uint32_t nowMs, uint32_t baud) const {
  const uint32_t age = nowMs - firstByteMs;
  if (age < maxFrameAgeMs) return true;
  if (!baud) return false;
  // Ten bits per byte at 8N1, rounded up. Use the actual compressed length.
  // Allow one 500-pixel RGBW transfer (20 ms) for the loop to service RX.
  // The protocol's 16-bit pixel count keeps the numerator within 32 bits.
  constexpr uint32_t serviceMs = 20;
  const uint32_t wireMs = (uint32_t(wireBytes) * 10000u + baud - 1u) / baud;
  return age < wireMs + serviceMs;
}

bool UsbFrameReceiver::append(const uint8_t *bytes, size_t count, uint32_t nowMs) {
  if (count == 0) return true;
  if (count > capacity - end && start != 0) {
    end -= start;
    memmove(data, data + start, end);
    start = 0;
  }
  if (count > capacity - end) {
    const size_t required = end + count;
    const size_t grown = capacity + capacity / 2;
    const size_t newCapacity = ((required > grown ? required : grown) + 127) / 128 * 128;
    auto *buffer = static_cast<uint8_t *>(realloc(data, newCapacity));
    if (buffer == nullptr) return false;
    data = buffer;
    capacity = newCapacity;
  }
  if (start == end) firstByteMs = nowMs;
  lastReadMs = nowMs;
  memcpy(data + end, bytes, count);
  end += count;
  return true;
}

/**
 * Looks for an early DPsoft frame in newly received data. Prefer an aligned
 * boundary when present. Remember an unconfirmed suffix across reads without
 * delaying delivery at the end of a batch.
 * @return true if the current frame was abandoned for a validated restart
 */
bool UsbFrameReceiver::resynchronize(const uint8_t *bytes, size_t available) {
  const bool complete = frameSize != 0 && available >= frameSize;
  const size_t limit = complete ? frameSize : available;
  const bool aligned = complete && available > frameSize
                       && matchesPrefix(bytes + frameSize, available - frameSize);
  size_t cursor = scanOffset < sizeof(prefix) ? sizeof(prefix) : scanOffset;
  scanOffset = limit;
  while (cursor < limit) {
    const auto *candidate = static_cast<const uint8_t *>(memchr(bytes + cursor, prefix[0], limit - cursor));
    if (!candidate) break;
    const size_t offset = candidate - bytes;
    const size_t remaining = available - offset;
    size_t rgb, length;
    const Layout status = readLayout(candidate, remaining, rgb, length);
    cursor = offset + 1;
    if (aligned && available - frameSize >= sizeof(prefix)) {
      // The missing bytes can equal the exact size of a shorter frame.
      // In that case both the replacement and its successor are aligned.
      if (status == Layout::Valid && length == frameSize - offset) {
        discard(offset);
        return true;
      }
      continue;
    }
    // The XOR checksum alone can match RGB data. Don't trust a speculative
    // strip resize until the replacement is complete or the stream has
    // demonstrably crossed the old boundary without a prefix.
    const bool unconfirmedResize = status == Layout::Valid && remaining < length
                                   && ledCount(candidate) != ledCount(bytes)
                                   && (!complete || available == frameSize || aligned);
    if (status == Layout::Incomplete || unconfirmedResize) {
      if (scanOffset == limit) {
        scanOffset = offset;
        if (candidateOffset != offset) {
          candidateOffset = offset;
          candidateMs = lastReadMs;
        }
      }
    } else if (status == Layout::Valid) {
      // If the candidate ends inside already buffered RGB, the following
      // bytes must also be consistent with a frame boundary.
      if (remaining <= length || matchesPrefix(candidate + length, remaining - length)) {
        discard(offset);
        return true;
      }
    }
  }
  return false;
}

bool UsbFrameReceiver::next(Frame &frame, Input input) {
  const bool idle = input == Input::IdleTimeout;
  while (start < end) {
    const auto *bytes = data + start;
    const size_t available = end - start;
    // A possible overlap was kept when the previous batch ended. Check the
    // original boundary first, even if the overlap looks like a valid header.
    if (retainedBytes && available >= retainedBytes + sizeof(prefix)
        && matchesPrefix(bytes + retainedBytes, available - retainedBytes)) {
      discard(retainedBytes);
      continue;
    }
    if (frameSize == 0 && readLayout(bytes, available, rgbOffset, frameSize) == Layout::Invalid) {
      discard(1);
      continue;
    }
    if (resynchronize(bytes, available)) continue;
    if (frameSize == 0 || available < frameSize) {
      if (!idle) return false;
      discard(1);
      continue;
    }

    // Only look ahead if there are more bytes to read in this pass.
    if (scanOffset < frameSize && input == Input::MoreQueued) return false;
    const uint8_t groups = bytes[headerSize] == 1 ? bytes[mapCountOffset] : 0;
    frame = {bytes + sizeof(prefix), ledCount(bytes), groups ? bytes + mapOffset : nullptr,
             groups, bytes + rgbOffset, {firstByteMs, frameSize}};
    return true;
  }
  return false;
}

void UsbFrameReceiver::consume() {
  if (!frameSize || frameSize > end - start) return;
  const size_t overlap = frameSize - scanOffset;
  discard(scanOffset);
  retainedBytes = overlap;
}

void UsbFrameReceiver::reset() {
  start = end = frameSize = rgbOffset = retainedBytes = scanOffset = 0;
  candidateOffset = firstByteMs = lastReadMs = candidateMs = 0;
}

void UsbFrameReceiver::discard(size_t count) {
  start += count;
  // A recovered frame starts at its own prefix, not at the abandoned header
  // or the later read that finally validated the replacement map.
  firstByteMs = count == candidateOffset ? candidateMs : lastReadMs;
  candidateOffset = 0;
  frameSize = rgbOffset = retainedBytes = scanOffset = 0;
  if (start == end) start = end = 0;
}
